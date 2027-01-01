/* andesite-installer: the graphical installer of the live system. It only asks;
 * andesite-install does the work, from the answers it gets on standard input. */
#include "setup.h"
#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>

#define MIN_BYTES (8ll << 30)

static const char *backend(void)
{
	const char *e = g_getenv("ANDESITE_INSTALL");
	return e ? e : "/usr/bin/andesite-install";
}

/* --- disk ------------------------------------------------------------------------------ */

static GtkWidget *disk_group, *disk_status, *crypt_row, *pass1, *pass2, *disk_note;
static GPtrArray *disk_rows;
static GSubprocess *scan;

static void disk_check(Flow *f)
{
	/* A scan can finish after Back has taken us to another page. */
	if (!g_str_equal(f->pages[f->at].id, "disk"))
		return;
	const char *a = gtk_editable_get_text(GTK_EDITABLE(pass1)), *b = gtk_editable_get_text(GTK_EDITABLE(pass2)), *note = "";
	f->a.encrypt = adw_expander_row_get_enable_expansion(ADW_EXPANDER_ROW(crypt_row));
	gboolean ok = f->a.disk != NULL;
	if (f->a.encrypt) {
		ok = ok && *a && g_str_equal(a, b);
		if (*b && !g_str_equal(a, b) && !g_str_has_prefix(a, b))
			note = _("The two passphrases are different.");
	}
	gtk_label_set_text(GTK_LABEL(disk_note), note);
	flow_set_ready(f, ok);
}

static void disk_chosen(GtkCheckButton *c, Flow *f)
{
	if (!gtk_check_button_get_active(c))
		return;
	g_free(f->a.disk), g_free(f->a.disk_title);
	f->a.disk = g_strdup(g_object_get_data(G_OBJECT(c), "device"));
	f->a.disk_title = g_strdup(g_object_get_data(G_OBJECT(c), "title"));
	disk_check(f);
}

static void disks_listed(GObject *o, GAsyncResult *r, gpointer data)
{
	Flow *f = data;
	g_autofree char *out = NULL;
	g_autoptr(GError) e = NULL;
	GtkWidget *first = NULL;
	guint n = 0;
	gboolean read_ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o), r, &out, NULL, &e);
	g_clear_object(&scan);
	if (g_cancellable_is_cancelled(f->cancel))
		return;
	gtk_widget_set_sensitive(disk_group, TRUE);
	if (!read_ok || !g_subprocess_get_successful(G_SUBPROCESS(o))) {
		gtk_label_set_text(GTK_LABEL(disk_status), e ? e->message : _("Could not list disks. Try refreshing the list."));
		return;
	}
	g_auto(GStrv) lines = g_strsplit(out ? out : "", "\n", -1);
	for (char **l = lines; *l; l++) {
		g_auto(GStrv) v = g_strsplit(*l, "\t", 4);
		if (g_strv_length(v) < 4)
			continue;
		gint64 size = g_ascii_strtoll(v[1], NULL, 10);
		g_autofree char *human = g_format_size_full(size, G_FORMAT_SIZE_IEC_UNITS), *title = NULL, *sub = NULL;
		g_strstrip(v[2]);
		title = g_strdup_printf("%s, %s", *v[2] ? v[2] : _("Disk"), human);
		if (size < MIN_BYTES)
			sub = g_strdup(_("Too small: 8 GiB are needed"));
		else
			sub = g_strdup_printf("%s: %s", v[0], *v[3] ? v[3] : _("empty"));
		GtkWidget *row = adw_action_row_new(), *c = gtk_check_button_new();
		adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
		adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
		adw_action_row_set_subtitle(ADW_ACTION_ROW(row), sub);
		adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("drive-harddisk-symbolic"));
		adw_action_row_add_suffix(ADW_ACTION_ROW(row), c);
		adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), c);
		gtk_widget_set_valign(c, GTK_ALIGN_CENTER);
		gtk_widget_set_sensitive(row, size >= MIN_BYTES);
		g_object_set_data_full(G_OBJECT(c), "device", g_strdup(v[0]), g_free);
		g_object_set_data_full(G_OBJECT(c), "title", g_strdup(title), g_free);
		if (first)
			gtk_check_button_set_group(GTK_CHECK_BUTTON(c), GTK_CHECK_BUTTON(first));
		else
			first = c;
		g_signal_connect(c, "toggled", G_CALLBACK(disk_chosen), f);
		adw_preferences_group_add(ADW_PREFERENCES_GROUP(disk_group), row);
		g_ptr_array_add(disk_rows, row);
		n += size >= MIN_BYTES;
	}
	gtk_label_set_text(GTK_LABEL(disk_status), n ? "" : _("There is no disk here that could take the system."));
	gtk_widget_set_visible(disk_status, !n);
	/* The only choice needs no click. */
	if (n == 1)
		for (guint i = 0; i < disk_rows->len; i++)
			if (gtk_widget_get_sensitive(disk_rows->pdata[i]))
				adw_action_row_activate(disk_rows->pdata[i]);
	disk_check(f);
}

static void disk_enter(Flow *f)
{
	if (f->a.disk) {
		disk_check(f);
		return;
	}
	flow_set_ready(f, FALSE);
	if (scan)
		return;
	g_clear_pointer(&f->a.disk_title, g_free);
	for (guint i = 0; i < disk_rows->len; i++)
		adw_preferences_group_remove(ADW_PREFERENCES_GROUP(disk_group), disk_rows->pdata[i]);
	g_ptr_array_set_size(disk_rows, 0);
	gtk_widget_set_visible(disk_status, TRUE);
	g_autoptr(GError) e = NULL;
	scan = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, &e, backend(), "--disks", NULL);
	if (scan) {
		gtk_label_set_text(GTK_LABEL(disk_status), _("Looking for disks…"));
		gtk_widget_set_sensitive(disk_group, FALSE);
		g_subprocess_communicate_utf8_async(scan, NULL, f->cancel, disks_listed, f);
	} else {
		gtk_label_set_text(GTK_LABEL(disk_status), e->message);
	}
}

static void rescan(GtkButton *b, Flow *f)
{
	g_clear_pointer(&f->a.disk, g_free);
	disk_enter(f);
}

static GtkWidget *page_disk(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16), *g2 = adw_preferences_group_new();
	disk_rows = g_ptr_array_new();
	disk_group = adw_preferences_group_new();
	GtkWidget *again = gtk_button_new_from_icon_name("view-refresh-symbolic");
	gtk_widget_add_css_class(again, "flat");
	gtk_widget_set_tooltip_text(again, _("Look for disks again"));
	g_signal_connect(again, "clicked", G_CALLBACK(rescan), f);
	adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(disk_group), _("Disks"));
	adw_preferences_group_set_header_suffix(ADW_PREFERENCES_GROUP(disk_group), again);
	disk_status = gtk_label_new("");
	gtk_label_set_wrap(GTK_LABEL(disk_status), TRUE);
	crypt_row = adw_expander_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(crypt_row), _("Encrypt the disk"));
	adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(crypt_row), _("Asks for a passphrase at every start. If it is lost, so are your files."));
	andesite_label(crypt_row, _("Encrypt the disk"));
	adw_expander_row_set_show_enable_switch(ADW_EXPANDER_ROW(crypt_row), TRUE);
	adw_expander_row_set_enable_expansion(ADW_EXPANDER_ROW(crypt_row), FALSE);
	pass1 = adw_password_entry_row_new(), pass2 = adw_password_entry_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(pass1), _("Passphrase"));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(pass2), _("Passphrase again"));
	adw_expander_row_add_row(ADW_EXPANDER_ROW(crypt_row), pass1);
	adw_expander_row_add_row(ADW_EXPANDER_ROW(crypt_row), pass2);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(g2), crypt_row);
	disk_note = gtk_label_new("");
	gtk_widget_add_css_class(disk_note, "warning");
	g_signal_connect_swapped(crypt_row, "notify::enable-expansion", G_CALLBACK(disk_check), f);
	g_signal_connect_swapped(pass1, "changed", G_CALLBACK(disk_check), f);
	g_signal_connect_swapped(pass2, "changed", G_CALLBACK(disk_check), f);
	gtk_box_append(GTK_BOX(box), disk_group);
	gtk_box_append(GTK_BOX(box), disk_status);
	gtk_box_append(GTK_BOX(box), g2);
	gtk_box_append(GTK_BOX(box), disk_note);
	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
	return scroll;
}

static gboolean disk_leave(Flow *f)
{
	g_free(f->a.passphrase);
	f->a.passphrase = g_strdup(gtk_editable_get_text(GTK_EDITABLE(pass1)));
	return TRUE;
}

/* --- summary ---------------------------------------------------------------------------- */

static GtkWidget *sum_rows[5], *sum_warning;

static GtkWidget *page_summary(Flow *f)
{
	const char *titles[] = { _("Disk"), _("Account"), _("Computer name"), _("Language and keyboard"), _("Time zone") };
	const char *icons[] = { "drive-harddisk-symbolic", "avatar-default-symbolic", "computer-symbolic",
				"input-keyboard-symbolic", "preferences-system-time-symbolic" };
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 20), *g = adw_preferences_group_new();
	for (guint i = 0; i < 5; i++) {
		sum_rows[i] = adw_action_row_new();
		gtk_widget_add_css_class(sum_rows[i], "property");
		adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(sum_rows[i]), FALSE);
		adw_preferences_row_set_title(ADW_PREFERENCES_ROW(sum_rows[i]), titles[i]);
		adw_action_row_add_prefix(ADW_ACTION_ROW(sum_rows[i]), gtk_image_new_from_icon_name(icons[i]));
		adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), sum_rows[i]);
	}
	sum_warning = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(sum_warning), TRUE);
	gtk_widget_add_css_class(sum_warning, "warning-box");
	gtk_box_append(GTK_BOX(box), g);
	gtk_box_append(GTK_BOX(box), sum_warning);
	return box;
}

static void summary_enter(Flow *f)
{
	Answers *a = &f->a;
	if (!a->disk || !a->user) /* started at this page, see flow_new() */
		return;
	g_autofree char *disk = g_strdup_printf("%s (%s)%s", a->disk_title, a->disk, a->encrypt ? _(", encrypted") : "");
	g_autofree char *user = *a->full_name ? g_strdup_printf("%s (%s)", a->full_name, a->user) : g_strdup(a->user);
	g_autofree char *lang = g_strdup_printf("%.5s, %s%s%s", a->language, a->layout, *a->variant ? " " : "", a->variant);
	const char *v[] = { disk, user, a->hostname, lang, a->timezone };
	for (guint i = 0; i < 5; i++)
		adw_action_row_set_subtitle(ADW_ACTION_ROW(sum_rows[i]), v[i]);
	g_autofree char *w = g_strdup_printf(_("Everything on “%s” will be erased. This cannot be undone."), a->disk_title);
	gtk_label_set_text(GTK_LABEL(sum_warning), w);
}

static void erase_confirmed(AdwAlertDialog *d, const char *response, Flow *f)
{
	if (g_str_equal(response, "erase"))
		flow_go(f, f->at + 1);
}

static gboolean summary_leave(Flow *f)
{
	g_autofree char *title = g_strdup_printf(_("Erase %s?"), f->a.disk_title);
	AdwDialog *d = adw_alert_dialog_new(title, _("All files, programs and systems on this disk will be gone."));
	adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", _("Cancel"), "erase", _("Erase and install"), NULL);
	adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "erase", ADW_RESPONSE_DESTRUCTIVE);
	adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
	g_signal_connect(d, "response", G_CALLBACK(erase_confirmed), f);
	adw_dialog_present(d, GTK_WIDGET(f->window));
	return FALSE;
}

/* --- progress ------------------------------------------------------------------------------ */

static GtkWidget *bar, *bar_text, *tip;
static GDataInputStream *lines;
static GSubprocess *job;
static char *failure;
static gboolean done;
static guint tip_at, tips_timer, glide_timer;
static double shown, target;

static const char *const tips[] = {
	N_("Press the Super key to open Start, then just type: it finds apps, settings, files, and software to install."),
	N_("Drag a window to the edge of the screen to give it half of it."),
	N_("Super and A opens the quick settings: network, sound, brightness."),
	N_("Updates arrive as a notification. One click installs them."),
	N_("Print takes a screenshot. With Shift and Super held, S lets you choose an area."),
	N_("Super and L locks the screen."),
};

static gboolean next_tip(gpointer data)
{
	gtk_label_set_text(GTK_LABEL(tip), _(tips[tip_at++ % G_N_ELEMENTS(tips)]));
	return G_SOURCE_CONTINUE;
}

static gboolean glide(gpointer data)
{
	double gap = target - shown;
	if (fabs(gap) < 0.001) {
		shown = target;
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), shown);
		glide_timer = 0;
		return G_SOURCE_REMOVE;
	}
	shown += gap * 0.08;
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), shown);
	return G_SOURCE_CONTINUE;
}

static gboolean progress_visible(void)
{
	GtkRoot *root = gtk_widget_get_root(bar);
	return gtk_widget_get_mapped(bar) && GTK_IS_WINDOW(root) && !gtk_window_is_suspended(GTK_WINDOW(root));
}

static void glide_start(void)
{
	if (!glide_timer && shown != target && progress_visible())
		glide_timer = g_timeout_add(50, glide, NULL);
}

static void stop_progress_timers(void)
{
	g_clear_handle_id(&tips_timer, g_source_remove);
	g_clear_handle_id(&glide_timer, g_source_remove);
}

static void sync_progress_timers(void)
{
	if (!job || !progress_visible()) {
		stop_progress_timers();
		return;
	}
	if (!tips_timer) {
		/* On return, show the latest backend value; don't replay missed frames. */
		shown = target;
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), shown);
		tips_timer = g_timeout_add_seconds(9, next_tip, NULL);
	}
}

static void progress_mapped(GtkWidget *widget, gpointer data)
{
	sync_progress_timers();
}

static void progress_unmapped(GtkWidget *widget, gpointer data)
{
	stop_progress_timers();
}

static void progress_suspended(GObject *window, GParamSpec *pspec, gpointer data)
{
	sync_progress_timers();
}

static void exited(GObject *o, GAsyncResult *r, gpointer data)
{
	Flow *f = data;
	g_autoptr(GError) e = NULL;
	gboolean success = g_subprocess_wait_check_finish(G_SUBPROCESS(o), r, &e);
	stop_progress_timers();
	g_clear_object(&lines);
	g_clear_object(&job);
	if (success && done && !failure) {
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 1);
		flow_go(f, f->at + 1);
		return;
	}
	const char *reason = failure ? failure : e ? e->message : _("The installer stopped before confirming completion.");
	g_autofree char *text = g_strdup_printf(_("%s\n\nCheck the disk and try again. The installation log is in /var/log/andesite-install.log."), reason);
	g_clear_pointer(&failure, g_free);
	g_clear_pointer(&f->a.disk, g_free);
	/* A failed installation may have changed the disk layout. Rescan before
	 * showing another summary or allowing another erase confirmation. */
	for (guint i = 0; i < f->n; i++)
		if (g_str_equal(f->pages[i].id, "disk")) {
			flow_go(f, i);
			break;
		}
	flow_alert(f, _("The installation did not finish"), text);
}

static void line_read(GObject *o, GAsyncResult *r, gpointer data)
{
	g_autoptr(GError) e = NULL;
	g_autofree char *l = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(o), r, NULL, &e);
	if (!l) {
		if (e && !failure)
			failure = g_strdup(e->message);
		g_subprocess_wait_check_async(job, NULL, exited, data);
		return;
	}
	if (g_str_has_prefix(l, "PROGRESS ")) {
		char *rest;
		gint64 percent = g_ascii_strtoll(l + 9, &rest, 10);
		if (rest != l + 9 && *rest == ' ' && percent >= 0 && percent <= 100) {
			target = percent / 100.0;
			glide_start();
			gtk_label_set_text(GTK_LABEL(bar_text), g_strstrip(rest));
		}
	} else if (g_str_has_prefix(l, "ERROR ")) {
		g_free(failure);
		failure = g_strdup(l + 6);
	} else if (g_str_equal(l, "DONE"))
		done = TRUE;
	g_data_input_stream_read_line_async(lines, G_PRIORITY_DEFAULT, NULL, line_read, data);
}

static void put(GString *s, const char *key, const char *value)
{
	/* One line each; nothing the user types may add another. */
	g_autofree char *v = g_strdup(value ? value : "");
	g_strdelimit(v, "\r\n", ' ');
	/* Matching quotes at both ends would be taken off. */
	g_string_append_printf(s, "%s=\"%s\"\n", key, v);
}

static void install_enter(Flow *f)
{
	Answers *a = &f->a;
	g_autoptr(GString) s = g_string_new("MODE=disk\nPROFILE=desktop\nUSER_ADMIN=yes\nFINISH=nothing\n");
	put(s, "DISK", a->disk);
	put(s, "ENCRYPT", a->encrypt ? "yes" : "no");
	if (a->encrypt)
		put(s, "PASSPHRASE", a->passphrase);
	put(s, "HOSTNAME", a->hostname);
	put(s, "TIMEZONE", a->timezone);
	put(s, "KEYMAP", a->keymap);
	put(s, "XKB_LAYOUT", a->layout);
	put(s, "XKB_VARIANT", a->variant);
	put(s, "LANGUAGE", a->language);
	put(s, "USER_NAME", a->user);
	put(s, "USER_FULLNAME", a->full_name);
	put(s, "USER_PASSWORD", a->password);
	put(s, "AUTOLOGIN", a->autologin ? "yes" : "no");
	put(s, "COLOR_SCHEME", a->scheme);
	put(s, "ACCENT", a->accent);
	put(s, "DESKTOP_STYLE", a->style);
	/* Whoever needs it here needs it there, from the login screen on. */
	put(s, "SCREEN_READER", g_settings_get_boolean(andesite_settings(), "screen-reader") ? "yes" : "no");

	g_autoptr(GError) e = NULL;
	const char *plain[] = { backend(), "--answers", "-", "--progress", NULL };
	const char *root[] = { "doas", "-n", backend(), "--answers", "-", "--progress", NULL };
	gboolean as_root = !g_getenv("ANDESITE_INSTALL");
	done = FALSE, shown = target = 0;
	g_clear_object(&job);
	g_clear_object(&lines);
	job = g_subprocess_newv(as_root ? root : plain, G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE, &e);
	if (!job) {
		explicit_bzero(s->str, s->len);
		flow_alert(f, _("The installer could not be started"), e->message);
		flow_go(f, f->at - 1);
		return;
	}
	GOutputStream *in = g_subprocess_get_stdin_pipe(job);
	g_output_stream_write_all(in, s->str, s->len, NULL, NULL, &e);
	explicit_bzero(s->str, s->len);
	g_output_stream_close(in, NULL, e ? NULL : &e);
	if (e)
		failure = g_strdup(e->message);
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), 0);
	gtk_label_set_text(GTK_LABEL(bar_text), _("Starting the installer…"));
	next_tip(NULL);
	sync_progress_timers();
	lines = g_data_input_stream_new(g_subprocess_get_stdout_pipe(job));
	g_data_input_stream_read_line_async(lines, G_PRIORITY_DEFAULT, NULL, line_read, f);
}

static GtkWidget *page_progress(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	bar = gtk_progress_bar_new();
	g_signal_connect(bar, "map", G_CALLBACK(progress_mapped), NULL);
	g_signal_connect(bar, "unmap", G_CALLBACK(progress_unmapped), NULL);
	g_signal_connect_object(f->window, "notify::suspended", G_CALLBACK(progress_suspended), bar, 0);
	bar_text = gtk_label_new(NULL);
	gtk_widget_add_css_class(bar_text, "heading");
	tip = gtk_label_new(NULL);
	gtk_label_set_wrap(GTK_LABEL(tip), TRUE);
	gtk_label_set_justify(GTK_LABEL(tip), GTK_JUSTIFY_CENTER);
	gtk_label_set_max_width_chars(GTK_LABEL(tip), 52);
	gtk_widget_add_css_class(tip, "dim-label");
	gtk_widget_set_margin_top(tip, 28);
	gtk_widget_set_size_request(tip, -1, 60);
	gtk_box_append(GTK_BOX(box), bar_text);
	gtk_box_append(GTK_BOX(box), bar);
	gtk_box_append(GTK_BOX(box), tip);
	return box;
}

/* --- done ------------------------------------------------------------------------------------ */

static void restart(GtkButton *b, gpointer data) { andesite_run(GTK_WIDGET(b), "Power", "Reboot", NULL, _("Restart")); }
static void stay(GtkButton *b, Flow *f) { gtk_window_destroy(f->window); }

static GtkWidget *page_done(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	GtkWidget *a = gtk_button_new_with_label(_("Restart now")), *b = gtk_button_new_with_label(_("Keep trying it out"));
	gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_add_css_class(a, "pill");
	gtk_widget_add_css_class(a, "suggested-action");
	gtk_widget_add_css_class(b, "pill");
	g_signal_connect(a, "clicked", G_CALLBACK(restart), f);
	g_signal_connect(b, "clicked", G_CALLBACK(stay), f);
	gtk_box_append(GTK_BOX(box), a);
	gtk_box_append(GTK_BOX(box), b);
	return box;
}

static const FlowPage pages[] = {
	{ .id = "language", .icon = "andesite-logo", .title = N_("Install Andesite"), .lead = N_("Which language do you want to use?"), .build = page_language },
	{ .id = "keyboard", .icon = "input-keyboard-symbolic", .title = N_("Keyboard"), .lead = N_("Which layout do your keys have?"), .build = page_keyboard, .enter = page_keyboard_enter },
	{ .id = "timezone", .icon = "preferences-system-time-symbolic", .title = N_("Time zone"), .lead = N_("Choose the city whose time you keep."), .build = page_timezone, .enter = page_timezone_enter },
	{ .id = "disk", .icon = "drive-harddisk-symbolic", .title = N_("Where to install"), .lead = N_("Andesite takes the whole disk. To share a disk with another system, use “andesite-install” in the terminal."), .build = page_disk, .enter = disk_enter, .leave = disk_leave },
	{ .id = "account", .title = N_("Your account"), .build = page_account, .enter = page_account_enter, .leave = page_account_leave },
	{ .id = "look", .icon = "applications-graphics-symbolic", .title = N_("Your look"), .lead = N_("You can change it at any time in Settings."), .build = page_look },
	{ .id = "summary", .title = N_("Ready to install"), .lead = N_("Nothing has been changed so far."), .build = page_summary, .enter = summary_enter, .leave = summary_leave, .next = N_("Install"), .destructive = TRUE },
	{ .id = "progress", .icon = "andesite-logo", .title = N_("Installing Andesite"), .lead = N_("This takes a few minutes. You can keep using the computer."), .build = page_progress, .enter = install_enter, .next = "", .no_back = TRUE, .block_close = TRUE },
	{ .id = "done", .icon = "object-select-symbolic", .title = N_("Andesite is installed"), .lead = N_("Remove the medium when the computer restarts."), .build = page_done, .next = "", .no_back = TRUE },
};

static void activate(GApplication *app, gpointer data)
{
	GtkWindow *w = gtk_application_get_active_window(GTK_APPLICATION(app));
	if (!w) {
		setup_init_style();
		Flow *f = flow_new(GTK_APPLICATION(app), pages, G_N_ELEMENTS(pages), FALSE);
		w = f->window;
		gtk_window_set_title(w, _("Install Andesite"));
	}
	gtk_window_present(w);
}

int main(int argc, char **argv)
{
	g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Installer", G_APPLICATION_DEFAULT_FLAGS);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	return g_application_run(G_APPLICATION(app), argc, argv);
}
