/* The pages that the assistant and the installer share. */
#include "setup.h"
#include "account-names.h"
#include <glib/gi18n.h>
#include <glib/gstdio.h>

static void set(char **p, const char *v)
{
	if (*p != v) {
		g_free(*p);
		*p = g_strdup(v);
	}
}

/* --- language ----------------------------------------------------------------- */

static const struct { const char *native, *english, *locale, *keyboard; } languages[] = {
	{ "English", "United States", "en_US", "English (US)" }, { "English", "United Kingdom", "en_GB", "English (UK)" },
	{ "Čeština", "Czech", "cs_CZ", "Czech" }, { "Dansk", "Danish", "da_DK", "Danish" },
	{ "Deutsch", "German", "de_DE", "German" }, { "Deutsch (Österreich)", "German, Austria", "de_AT", "German" },
	{ "Deutsch (Schweiz)", "German, Switzerland", "de_CH", "German (Switzerland)" },
	{ "Eesti", "Estonian", "et_EE", "Estonian" }, { "Español", "Spanish", "es_ES", "Spanish" },
	{ "Español (México)", "Spanish, Mexico", "es_MX", "Spanish (Latin America)" },
	{ "Français", "French", "fr_FR", "French" }, { "Français (Canada)", "French, Canada", "fr_CA", "Canadian (French)" },
	{ "Gaeilge", "Irish", "ga_IE", "Irish" }, { "Hrvatski", "Croatian", "hr_HR", "Croatian" },
	{ "Íslenska", "Icelandic", "is_IS", "Icelandic" }, { "Italiano", "Italian", "it_IT", "Italian" },
	{ "Latviešu", "Latvian", "lv_LV", "Latvian" }, { "Lietuvių", "Lithuanian", "lt_LT", "Lithuanian" },
	{ "Magyar", "Hungarian", "hu_HU", "Hungarian" }, { "Nederlands", "Dutch", "nl_NL", "Dutch" },
	{ "Norsk bokmål", "Norwegian", "nb_NO", "Norwegian" }, { "Polski", "Polish", "pl_PL", "Polish" },
	{ "Português", "Portuguese", "pt_PT", "Portuguese" }, { "Português (Brasil)", "Portuguese, Brazil", "pt_BR", "Portuguese (Brazil)" },
	{ "Română", "Romanian", "ro_RO", "Romanian" }, { "Slovenčina", "Slovak", "sk_SK", "Slovak" },
	{ "Slovenščina", "Slovenian", "sl_SI", "Slovenian" }, { "Suomi", "Finnish", "fi_FI", "Finnish" },
	{ "Svenska", "Swedish", "sv_SE", "Swedish" }, { "Türkçe", "Turkish", "tr_TR", "Turkish" },
	{ "Ελληνικά", "Greek", "el_GR", "Greek" }, { "Български", "Bulgarian", "bg_BG", "Bulgarian" },
	{ "Русский", "Russian", "ru_RU", "Russian" }, { "Српски", "Serbian", "sr_RS", "Serbian" },
	{ "Українська", "Ukrainian", "uk_UA", "Ukrainian" }, { "ქართული", "Georgian", "ka_GE", "Georgian" },
	{ "עברית", "Hebrew", "he_IL", "Hebrew" }, { "فارسی", "Persian", "fa_IR", "Persian" },
	{ "한국어", "Korean", "ko_KR", "Korean" }, { "日本語", "Japanese", "ja_JP", "Japanese" },
	{ "简体中文", "Chinese, simplified", "zh_CN", "English (US)" }, { "繁體中文", "Chinese, traditional", "zh_TW", "English (US)" },
};
static gboolean keyboard_chosen, timezone_chosen;

static void language_chosen(Flow *f, guint i)
{
	g_free(f->a.language);
	f->a.language = g_strconcat(languages[i].locale, ".UTF-8", NULL);
}

static guint language_index(Flow *f)
{
	for (guint i = 0; i < G_N_ELEMENTS(languages); i++)
		if (g_str_has_prefix(f->a.language, languages[i].locale))
			return i;
	return 0;
}

GtkWidget *page_language(Flow *f)
{
	static const char *titles[G_N_ELEMENTS(languages) + 1], *details[G_N_ELEMENTS(languages) + 1];
	for (guint i = 0; i < G_N_ELEMENTS(languages); i++)
		titles[i] = languages[i].native, details[i] = languages[i].english;
	GtkWidget *w = choice_list(f, titles, details, language_chosen);
	choice_list_select(w, language_index(f));
	return w;
}

/* --- keyboard ------------------------------------------------------------------ */

static GPtrArray *kb_titles, *kb_rows; /* names, and the four fields */
static GtkWidget *kb_list;

static void load_keyboards(void)
{
	const char *files[] = { g_getenv("ANDESITE_KEYBOARDS"), "/usr/share/andesite/keyboards" };
	g_autofree char *text = NULL;
	kb_titles = g_ptr_array_new(), kb_rows = g_ptr_array_new();
	for (guint i = 0; i < 2 && !text; i++)
		if (files[i])
			g_file_get_contents(files[i], &text, NULL, NULL);
	g_auto(GStrv) lines = g_strsplit(text ? text : "English (US)\tus\t\tus\n", "\n", -1);
	for (char **l = lines; *l; l++) {
		char **v = g_strsplit(*l, "\t", 4);
		if (**l != '#' && g_strv_length(v) == 4) {
			g_ptr_array_add(kb_titles, v[0]);
			g_ptr_array_add(kb_rows, v);
		} else
			g_strfreev(v);
	}
	g_ptr_array_add(kb_titles, NULL);
}

/* Use the layout in this session at once, so that the next pages are typed with it. */
static void apply_keyboard(Flow *f)
{
	if (!f->assistant) {
		g_autofree char *full = *f->a.variant ? g_strdup_printf("%s(%s)", f->a.layout, f->a.variant) : g_strdup(f->a.layout);
		const char *v[] = { full, NULL };
		g_settings_set_strv(andesite_settings(), "keyboard-layouts", v);
		return;
	}
	const char *config = g_getenv("XDG_CONFIG_HOME");
	if (!config)
		return;
	g_autofree char *file = g_build_filename(config, "labwc", "environment", NULL);
	g_autofree char *text = g_strdup_printf("XKB_DEFAULT_LAYOUT=%s\nXKB_DEFAULT_VARIANT=%s\n", f->a.layout, f->a.variant);
	const char *argv[] = { "labwc", "--reconfigure", NULL };
	if (g_file_set_contents(file, text, -1, NULL))
		g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}

static void use_keyboard(Flow *f, guint i)
{
	char **v = kb_rows->pdata[i];
	set(&f->a.layout, v[1]);
	set(&f->a.variant, v[2]);
	set(&f->a.keymap, v[3]);
	apply_keyboard(f);
}

static void keyboard_picked(Flow *f, guint i)
{
	keyboard_chosen = TRUE;
	use_keyboard(f, i);
}

GtkWidget *page_keyboard(Flow *f)
{
	load_keyboards();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *try = gtk_entry_new();
	kb_list = choice_list(f, (const char *const *)kb_titles->pdata, NULL, keyboard_picked);
	gtk_entry_set_placeholder_text(GTK_ENTRY(try), _("Type here to try the keyboard"));
	andesite_label(try, _("Type here to try the keyboard"));
	gtk_box_append(GTK_BOX(box), kb_list);
	gtk_box_append(GTK_BOX(box), try);
	return box;
}

void page_keyboard_enter(Flow *f)
{
	if (keyboard_chosen)
		return;
	const char *want = languages[language_index(f)].keyboard;
	for (guint i = 0; i < kb_rows->len; i++)
		if (g_str_equal(kb_titles->pdata[i], want)) {
			choice_list_select(kb_list, i);
			use_keyboard(f, i);
			return;
		}
}

/* --- time zone ------------------------------------------------------------------ */

/* A zone file is read for every city in zone.tab (about 400), which is slow enough
 * to be noticed on the main loop. Build the list in a thread. */
typedef struct {
	GPtrArray *ids, *titles, *details;
	GHashTable *first; /* country: its first zone in zone.tab, the largest or capital one */
} ZoneList;

static GPtrArray *tz_ids, *tz_titles, *tz_details;
static GHashTable *tz_first;
static GtkWidget *tz_page, *tz_list, *tz_loading, *tz_spinner;
static gboolean tz_loaded, tz_starting;

/* zone.tab goes by country; people look for the city. */
static int by_city(gconstpointer a, gconstpointer b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b, *s = strrchr(x, '/'), *t = strrchr(y, '/');
	return g_ascii_strcasecmp(s ? s + 1 : x, t ? t + 1 : y);
}

static void zone_list_free(ZoneList *z)
{
	if (!z)
		return;
	g_ptr_array_free(z->ids, TRUE);
	g_ptr_array_free(z->titles, TRUE);
	g_ptr_array_free(z->details, TRUE);
	g_hash_table_destroy(z->first);
	g_free(z);
}

static ZoneList *load_zones(GCancellable *cancellable)
{
	ZoneList *z = g_new0(ZoneList, 1);
	z->ids = g_ptr_array_new_with_free_func(g_free);
	z->titles = g_ptr_array_new_with_free_func(g_free);
	z->details = g_ptr_array_new_with_free_func(g_free);
	z->first = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	const char *path = g_getenv("ANDESITE_ZONEINFO_TAB");
	g_autofree char *text = NULL;
	g_file_get_contents(path ? path : "/usr/share/zoneinfo/zone.tab", &text, NULL, NULL);
	g_auto(GStrv) lines = g_strsplit(text ? text : "", "\n", -1);
	g_autoptr(GPtrArray) sorted = g_ptr_array_new_with_free_func(g_free);
	for (char **l = lines; *l; l++) {
		if (g_cancellable_is_cancelled(cancellable))
			goto cancelled;
		g_auto(GStrv) v = g_strsplit(*l, "\t", 4);
		if (**l == '#' || g_strv_length(v) < 3)
			continue;
		if (!g_hash_table_contains(z->first, v[0]))
			g_hash_table_insert(z->first, g_strdup(v[0]), g_strdup(v[2]));
		g_ptr_array_add(sorted, g_strdup(v[2]));
	}
	g_ptr_array_add(sorted, g_strdup("UTC"));
	g_ptr_array_sort(sorted, by_city);
	for (guint i = 0; i < sorted->len; i++) {
		if (g_cancellable_is_cancelled(cancellable))
			goto cancelled;
		const char *id = sorted->pdata[i], *city = strrchr(id, '/');
		char *title = g_strdelimit(g_strdup(city ? city + 1 : id), "_", ' ');
		g_autoptr(GTimeZone) zone = g_time_zone_new_identifier(id);
		g_autoptr(GDateTime) now = zone ? g_date_time_new_now(zone) : NULL;
		g_autofree char *time = now ? g_date_time_format(now, "%H:%M") : g_strdup("");
		g_autofree char *region = city ? g_strndup(id, city - id) : g_strdup("");
		g_strdelimit(region, "_", ' ');
		g_ptr_array_add(z->ids, g_strdup(id));
		g_ptr_array_add(z->titles, title);
		g_ptr_array_add(z->details, *region ? g_strdup_printf("%s   %s", region, time) : g_strdup(time));
	}
	g_ptr_array_add(z->titles, NULL);
	g_ptr_array_add(z->details, NULL);
	return z;
cancelled:
	zone_list_free(z);
	return NULL;
}

static void zone_picked(Flow *f, guint i)
{
	timezone_chosen = TRUE;
	set(&f->a.timezone, tz_ids->pdata[i]);
}

static void show_loaded_zones(GtkWidget *page, Flow *f)
{
	/* During a stack transition both pages can be mapped. The answer and
	 * the chooser belong only to the page the person is actually on. */
	if (tz_loaded && !tz_list && gtk_widget_get_mapped(page) &&
	    f->pages && f->at < f->n && g_str_equal(f->pages[f->at].id, "timezone"))
		page_timezone_enter(f);
}

static void zones_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
	Flow *f = data;
	ZoneList *z = g_task_propagate_pointer(G_TASK(result), NULL);
	if (!z)
		return;
	if (g_cancellable_is_cancelled(f->cancel) || tz_loaded) {
		zone_list_free(z);
		return;
	}
	tz_ids = z->ids, tz_titles = z->titles, tz_details = z->details, tz_first = z->first;
	g_free(z);
	tz_loaded = TRUE;
	if (tz_spinner)
		gtk_spinner_stop(GTK_SPINNER(tz_spinner));
	if (tz_loading && tz_page) {
		gtk_box_remove(GTK_BOX(tz_page), tz_loading);
		tz_loading = NULL, tz_spinner = NULL;
	}
	if (tz_page)
		show_loaded_zones(tz_page, f);
}

static void zones_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
	Flow *f = data;
	g_task_return_pointer(task, load_zones(f->cancel), (GDestroyNotify)zone_list_free);
}

GtkWidget *page_timezone(Flow *f)
{
	tz_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
	tz_list = NULL;
	timezone_chosen = FALSE;
	g_signal_connect(tz_page, "map", G_CALLBACK(show_loaded_zones), f);
	if (tz_loaded)
		return tz_page;
	GtkWidget *loading = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12), *label = gtk_label_new(_("Loading time zones…"));
	gtk_widget_set_valign(loading, GTK_ALIGN_CENTER);
	gtk_widget_set_vexpand(loading, TRUE);
	gtk_widget_add_css_class(label, "dim-label");
	tz_spinner = gtk_spinner_new();
	gtk_widget_set_size_request(tz_spinner, 32, 32);
	gtk_spinner_start(GTK_SPINNER(tz_spinner));
	gtk_box_append(GTK_BOX(loading), tz_spinner);
	gtk_box_append(GTK_BOX(loading), label);
	tz_loading = loading;
	gtk_box_append(GTK_BOX(tz_page), loading);
	if (!tz_starting) {
		tz_starting = TRUE;
		GTask *task = g_task_new(NULL, NULL, zones_loaded, f);
		g_task_set_task_data(task, f, NULL);
		g_task_run_in_thread(task, zones_worker);
		g_object_unref(task);
	}
	return tz_page;
}

void page_timezone_enter(Flow *f)
{
	if (timezone_chosen)
		return;
	if (!tz_loaded) {
		/* A valid zone until the list arrives; replaced when it does. */
		set(&f->a.timezone, "UTC");
		return;
	}
	if (!tz_list && gtk_widget_get_mapped(tz_page)) {
		tz_list = choice_list(f, (const char *const *)tz_titles->pdata, (const char *const *)tz_details->pdata, zone_picked);
		gtk_box_append(GTK_BOX(tz_page), tz_list);
	}
	const char *country = strchr(f->a.language, '_');
	g_autofree char *code = country ? g_strndup(country + 1, 2) : g_strdup("");
	const char *zone = g_hash_table_lookup(tz_first, code);
	guint at = tz_ids->len - 1;
	for (guint i = 0; zone && i < tz_ids->len; i++)
		if (g_str_equal(zone, tz_ids->pdata[i])) {
			at = i;
			break;
		}
	set(&f->a.timezone, tz_ids->pdata[at]);
	if (tz_list)
		choice_list_select(tz_list, at);
}

/* --- account -------------------------------------------------------------------- */

static GtkWidget *ac_page, *ac_full, *ac_user, *ac_pass, *ac_again, *ac_host, *ac_auto, *ac_avatar, *ac_note;
static gboolean user_edited, host_edited, filling;

static char *ascii_name(const char *s)
{
	g_autofree char *plain = g_str_to_ascii(s, "C"), *low = g_ascii_strdown(plain, -1);
	GString *o = g_string_new(NULL);
	for (const char *p = low; *p; p++) {
		if (g_ascii_islower(*p) || (o->len && (g_ascii_isdigit(*p) || *p == '-' || *p == '_')))
			g_string_append_c(o, *p);
		else if (*p == ' ' && o->len)
			break;
	}
	return g_string_free(o, FALSE);
}

typedef enum { ACCOUNT_INVALID, ACCOUNT_TAKEN, ACCOUNT_UNCHECKED, ACCOUNT_AVAILABLE } AccountNameCheck;

static AccountNameCheck user_name_check(const char *s)
{
	if (!g_regex_match_simple("^[a-z_][a-z0-9_-]{0,30}$", s, 0, 0))
		return ACCOUNT_INVALID;
	if (g_str_equal(s, "root") || g_str_equal(s, "live") || g_str_equal(s, "greeter") ||
	    g_str_equal(s, "nobody") || g_str_equal(s, "daemon") || g_str_equal(s, "bin"))
		return ACCOUNT_TAKEN;
	AccountNames *names = g_object_get_data(G_OBJECT(ac_page), "account-names");
	if (!names)
		return ACCOUNT_UNCHECKED;
	return account_names_contains(names, s) ? ACCOUNT_TAKEN : ACCOUNT_AVAILABLE;
}

static void free_account_names(gpointer data)
{
	account_names_free(data);
}

static gboolean good_host(const char *s) { return g_regex_match_simple("^[a-zA-Z0-9]([a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?$", s, 0, 0); }

static void account_check(Flow *f)
{
	const char *full = gtk_editable_get_text(GTK_EDITABLE(ac_full)), *user = gtk_editable_get_text(GTK_EDITABLE(ac_user));
	const char *pass = gtk_editable_get_text(GTK_EDITABLE(ac_pass)), *again = gtk_editable_get_text(GTK_EDITABLE(ac_again));
	const char *host = gtk_editable_get_text(GTK_EDITABLE(ac_host)), *note = "";
	AccountNameCheck user_status = user_name_check(user);
	if (*user && user_status == ACCOUNT_INVALID)
		note = _("The account name needs small letters, digits, - or _, and must start with a letter or _.");
	else if (*user && user_status == ACCOUNT_TAKEN)
		note = _("This account name is already in use or reserved. Choose another name.");
	else if (*user && user_status == ACCOUNT_UNCHECKED)
		note = _("Could not check account names. Go back and try again.");
	else if (*host && !good_host(host))
		note = _("The computer name can have letters, digits and hyphens.");
	else if (strpbrk(full, ":,"))
		note = _("The name must not have a colon or comma.");
	else if (*again && !g_str_equal(pass, again) && !g_str_has_prefix(pass, again))
		note = _("The two passwords are different.");
	else if (*pass && g_utf8_strlen(pass, -1) < 6 && *again)
		note = _("This is a short password. Longer ones are safer.");
	gboolean ok = user_status == ACCOUNT_AVAILABLE && good_host(host) && *pass && g_str_equal(pass, again) && !strpbrk(full, ":,");
	gtk_label_set_text(GTK_LABEL(ac_note), note);
	adw_avatar_set_text(ADW_AVATAR(ac_avatar), *full ? full : *user ? user : NULL);
	flow_set_ready(f, ok);
}

static void full_changed(GtkEditable *e, Flow *f)
{
	g_autofree char *u = ascii_name(gtk_editable_get_text(e));
	filling = TRUE;
	if (!user_edited)
		gtk_editable_set_text(GTK_EDITABLE(ac_user), u);
	if (!host_edited) {
		g_autofree char *h = *u ? g_strconcat(u, "-pc", NULL) : g_strdup("andesite");
		g_strdelimit(h, "_", '-');
		gtk_editable_set_text(GTK_EDITABLE(ac_host), h);
	}
	filling = FALSE;
	account_check(f);
}

static void user_changed(GtkEditable *e, Flow *f)
{
	if (!filling)
		user_edited = *gtk_editable_get_text(e) != 0;
	account_check(f);
}

static void host_changed(GtkEditable *e, Flow *f)
{
	if (!filling)
		host_edited = *gtk_editable_get_text(e) != 0;
	account_check(f);
}

GtkWidget *page_account(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14), *a = adw_preferences_group_new(), *b = adw_preferences_group_new();
	ac_page = box;
	ac_avatar = adw_avatar_new(76, NULL, TRUE);
	ac_full = adw_entry_row_new(), ac_user = adw_entry_row_new();
	ac_pass = adw_password_entry_row_new(), ac_again = adw_password_entry_row_new();
	ac_host = adw_entry_row_new(), ac_auto = adw_switch_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ac_full), _("Your name"));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ac_user), _("Account name"));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ac_pass), _("Password"));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ac_again), _("Password again"));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ac_host), _("Name of this computer"));
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(ac_auto), _("Log in without the password"));
	adw_action_row_set_subtitle(ADW_ACTION_ROW(ac_auto), _("Anyone who starts the computer gets to your files"));
	GtkWidget *rows[] = { ac_full, ac_user, ac_pass, ac_again };
	for (guint i = 0; i < 4; i++)
		adw_preferences_group_add(ADW_PREFERENCES_GROUP(a), rows[i]);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(b), ac_host);
	adw_preferences_group_add(ADW_PREFERENCES_GROUP(b), ac_auto);
	ac_note = gtk_label_new("");
	gtk_label_set_wrap(GTK_LABEL(ac_note), TRUE);
	gtk_widget_add_css_class(ac_note, "warning");
	gtk_box_append(GTK_BOX(box), ac_avatar);
	gtk_box_append(GTK_BOX(box), a);
	gtk_box_append(GTK_BOX(box), b);
	gtk_box_append(GTK_BOX(box), ac_note);
	gtk_editable_set_text(GTK_EDITABLE(ac_host), "andesite");
	g_signal_connect(ac_full, "changed", G_CALLBACK(full_changed), f);
	g_signal_connect(ac_user, "changed", G_CALLBACK(user_changed), f);
	g_signal_connect(ac_host, "changed", G_CALLBACK(host_changed), f);
	g_signal_connect_swapped(ac_pass, "changed", G_CALLBACK(account_check), f);
	g_signal_connect_swapped(ac_again, "changed", G_CALLBACK(account_check), f);
	GtkWidget *scroll = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
	gtk_widget_set_vexpand(scroll, TRUE);
	return scroll;
}

void page_account_enter(Flow *f)
{
	/* Refresh only on entry, not on every keystroke. Both backends validate
	 * again before using a name, in case the local snapshot becomes stale. */
	g_object_set_data_full(G_OBJECT(ac_page), "account-names",
			      account_names_read("/etc/passwd", "/etc/group"), free_account_names);
	account_check(f);
	gtk_widget_grab_focus(ac_full);
}

gboolean page_account_leave(Flow *f)
{
	set(&f->a.full_name, gtk_editable_get_text(GTK_EDITABLE(ac_full)));
	set(&f->a.user, gtk_editable_get_text(GTK_EDITABLE(ac_user)));
	set(&f->a.password, gtk_editable_get_text(GTK_EDITABLE(ac_pass)));
	set(&f->a.hostname, gtk_editable_get_text(GTK_EDITABLE(ac_host)));
	f->a.autologin = adw_switch_row_get_active(ADW_SWITCH_ROW(ac_auto));
	return TRUE;
}

/* --- look ------------------------------------------------------------------------- */

static const struct { const char *name, *hex; } accents[] = {
	{ "ember", "#d9691f" }, { "blue", "#3a78c9" }, { "teal", "#1f8a91" }, { "green", "#4a8b3b" }, { "yellow", "#a87a10" },
	{ "red", "#cf4452" }, { "pink", "#c44f8c" }, { "purple", "#8659bd" }, { "slate", "#62708a" },
};
static GtkWidget *swatches[G_N_ELEMENTS(accents)];

static void scheme_toggled(GtkToggleButton *b, Flow *f)
{
	if (!gtk_toggle_button_get_active(b))
		return;
	set(&f->a.scheme, g_object_get_data(G_OBJECT(b), "scheme"));
	g_settings_set_string(andesite_settings(), "color-scheme", f->a.scheme);
}

static void mark_accent(Flow *f)
{
	for (guint i = 0; i < G_N_ELEMENTS(accents); i++)
		andesite_option_mark(swatches[i], g_str_equal(accents[i].name, f->a.accent), NULL);
}

static void accent_clicked(GtkButton *b, Flow *f)
{
	set(&f->a.accent, g_object_get_data(G_OBJECT(b), "accent"));
	g_settings_set_string(andesite_settings(), "accent", f->a.accent);
	mark_accent(f);
}

static void style_toggled(GtkToggleButton *b, Flow *f)
{
	if (!gtk_toggle_button_get_active(b))
		return;
	set(&f->a.style, g_object_get_data(G_OBJECT(b), "style"));
	g_settings_set_string(andesite_settings(), "desktop-style", f->a.style);
}

/* A little picture of a desktop. */
static void draw_scheme(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
	gboolean light = GPOINTER_TO_INT(data);
	double bg = light ? .82 : .10, win = light ? .98 : .17, bar = light ? .93 : .13, text = light ? .35 : .75;
	GdkRGBA accent;
	gdk_rgba_parse(&accent, andesite_accent_hex());
#define BOX(x, y, ww, hh, r)                                                                                          \
	cairo_new_sub_path(cr), cairo_arc(cr, x + ww - r, y + r, r, -G_PI / 2, 0), cairo_arc(cr, x + ww - r, y + hh - r, r, 0, G_PI / 2), \
		cairo_arc(cr, x + r, y + hh - r, r, G_PI / 2, G_PI), cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI), cairo_close_path(cr)
	BOX(0, 0, w, h, 12);
	cairo_set_source_rgb(cr, bg, bg * 1.01, bg * (light ? 1.04 : 1.2));
	cairo_fill(cr);
	BOX(w * .16, h * .16, w * .56, h * .54, 7);
	cairo_set_source_rgb(cr, win, win, win * (light ? 1 : 1.12));
	cairo_fill(cr);
	for (int i = 0; i < 3; i++) {
		BOX(w * .22, h * (.32 + .1 * i), w * (.4 - .08 * i), 5, 2.5);
		cairo_set_source_rgba(cr, text, text, text, .55);
		cairo_fill(cr);
	}
	BOX(w * .22, h * .22, w * .16, 7, 3.5);
	gdk_cairo_set_source_rgba(cr, &accent);
	cairo_fill(cr);
	cairo_rectangle(cr, 0, h * .85, w, h * .15 - 12);
	BOX(0, h * .84, w, h * .16, 0.01);
	cairo_set_source_rgb(cr, bar, bar, bar * (light ? 1 : 1.2));
	BOX(w * .04, h * .84, w * .92, h * .11, 5);
	cairo_fill(cr);
	for (int i = 0; i < 4; i++) {
		BOX(w * (.38 + .07 * i), h * .87, h * .055, h * .055, 2);
		if (i)
			cairo_set_source_rgba(cr, text, text, text, .5);
		else
			gdk_cairo_set_source_rgba(cr, &accent);
		cairo_fill(cr);
	}
}

GtkWidget *page_look(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18), *cards = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 20);
	const char *ids[] = { "dark", "light" }, *names[] = { _("Dark"), _("Light") };
	GtkWidget *first = NULL;
	gtk_widget_set_halign(cards, GTK_ALIGN_CENTER);
	for (int i = 0; i < 2; i++) {
		GtkWidget *b = gtk_toggle_button_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *d = gtk_drawing_area_new();
		gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(d), 236);
		gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(d), 148);
		gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(d), draw_scheme, GINT_TO_POINTER(i), NULL);
		g_signal_connect_object(andesite_settings(), "changed::accent", G_CALLBACK(gtk_widget_queue_draw), d, G_CONNECT_SWAPPED);
		gtk_box_append(GTK_BOX(v), d);
		gtk_box_append(GTK_BOX(v), gtk_label_new(names[i]));
		gtk_button_set_child(GTK_BUTTON(b), v);
		andesite_label(b, names[i]);
		gtk_widget_add_css_class(b, "scheme-card");
		gtk_widget_add_css_class(b, "flat");
		g_object_set_data(G_OBJECT(b), "scheme", (gpointer)ids[i]);
		if (first)
			gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(b), GTK_TOGGLE_BUTTON(first));
		else
			first = b;
		if (g_str_equal(ids[i], f->a.scheme))
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
		g_signal_connect(b, "toggled", G_CALLBACK(scheme_toggled), f);
		gtk_box_append(GTK_BOX(cards), b);
	}
	GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *l = gtk_label_new(_("Accent color"));
	gtk_widget_add_css_class(l, "heading");
	gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
	g_autoptr(GString) css = g_string_new(NULL);
	for (guint i = 0; i < G_N_ELEMENTS(accents); i++) {
		GtkWidget *b = swatches[i] = andesite_option_new(accents[i].name);
		g_autofree char *cls = g_strdup_printf("swatch-%s", accents[i].name);
		g_string_append_printf(css, "button.%s { background: %s; }\n", cls, accents[i].hex);
		gtk_widget_add_css_class(b, "accent-swatch");
		gtk_widget_add_css_class(b, cls);
		gtk_widget_set_tooltip_text(b, accents[i].name);
		g_object_set_data(G_OBJECT(b), "accent", (gpointer)accents[i].name);
		g_signal_connect(b, "clicked", G_CALLBACK(accent_clicked), f);
		gtk_box_append(GTK_BOX(row), b);
	}
	g_autoptr(GtkCssProvider) p = gtk_css_provider_new();
	gtk_css_provider_load_from_string(p, css->str);
	gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
	mark_accent(f);
	/* The two styles as in Settings > Look, which has pictures of them. */
	const char *styles[] = { "taskbar", "dock" }, *style_names[] = { _("Taskbar"), _("Menu bar and dock") };
	GtkWidget *style = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *style_title = gtk_label_new(_("Desktop"));
	gtk_widget_add_css_class(style_title, "heading");
	gtk_widget_add_css_class(style, "linked");
	gtk_widget_set_halign(style, GTK_ALIGN_CENTER);
	first = NULL;
	for (int i = 0; i < 2; i++) {
		GtkWidget *b = gtk_toggle_button_new_with_label(style_names[i]);
		gtk_widget_set_size_request(b, 170, -1);
		g_object_set_data(G_OBJECT(b), "style", (gpointer)styles[i]);
		if (first)
			gtk_toggle_button_set_group(GTK_TOGGLE_BUTTON(b), GTK_TOGGLE_BUTTON(first));
		else
			first = b;
		gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), g_str_equal(styles[i], f->a.style));
		g_signal_connect(b, "toggled", G_CALLBACK(style_toggled), f);
		gtk_box_append(GTK_BOX(style), b);
	}
	gtk_box_append(GTK_BOX(box), cards);
	gtk_box_append(GTK_BOX(box), style_title);
	gtk_box_append(GTK_BOX(box), style);
	gtk_box_append(GTK_BOX(box), l);
	gtk_box_append(GTK_BOX(box), row);
	return box;
}
