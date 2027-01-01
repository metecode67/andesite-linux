/* andesite-greeter: the login screen. Runs as the user "greeter" and can do
 * nothing by itself; andesite-sessiond checks the password and starts the session. */
#include <andesite.h>
#include <glib/gi18n.h>
#include "client.h"
#include "resources.h"

typedef struct { char *name, *full, *icon; gboolean password; GtkWidget *button; } User;

typedef struct {
	GtkWindow *window;
	GtkWidget *background, *clock, *date, *avatar, *name, *login, *password, *hint, *go, *spinner, *people, *entry_row, *session_button;
	GPtrArray *users;
	User *current;       /* NULL: "another account", with the name typed */
	GPtrArray *sessions; /* id, title, id, title... */
	char *session;
	char *last_user;
	guint focus_idle, clock_timer;
	GdkDevice *keyboard;
	GCancellable *background_cancel;
	gboolean busy, caps, retry, selected;
} Greeter;

static void user_free(gpointer p)
{
	User *u = p;
	g_free(u->name), g_free(u->full), g_free(u->icon), g_free(u);
}

static const char *title_of(User *u) { return *u->full ? u->full : u->name; }

static void hint(Greeter *g, const char *text, gboolean error)
{
	gtk_label_set_text(GTK_LABEL(g->hint), text ? text : "");
	andesite_say(g->window, text);
	if (error)
		gtk_widget_add_css_class(g->hint, "greeter-error");
	else
		gtk_widget_remove_css_class(g->hint, "greeter-error");
}

static void idle_hint(Greeter *g)
{
	hint(g, g->caps ? _("Caps Lock is on") : g->current && !g->current->password ? _("No password is needed") : "", FALSE);
}

static void set_busy(Greeter *g, gboolean busy)
{
	g->busy = busy;
	/* The password stays editable: typing the next one goes on while the last is checked. */
	gtk_widget_set_sensitive(g->go, !busy);
	gtk_widget_set_sensitive(g->people, !busy);
	gtk_stack_set_visible_child_name(GTK_STACK(g->spinner), busy ? "busy" : "go");
}

static void focus_widget(Greeter *g, GtkWidget *widget)
{
	/* Grabbing an entry's focus again selects its text, which would replace what is being typed. */
	GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(g->window));
	if (focus && (focus == widget || gtk_widget_is_ancestor(focus, widget)))
		return;
	gtk_widget_grab_focus(widget);
}

static void select_user(Greeter *g, User *u)
{
	/* What was typed while the screen was starting belongs to the first account; switching clears it. */
	if (g->selected || !u)
		gtk_editable_set_text(GTK_EDITABLE(g->password), "");
	g->selected = TRUE;
	g->current = u;
	for (guint i = 0; i < g->users->len; i++) {
		User *o = g->users->pdata[i];
		if (!o->button)
			continue;
		andesite_option_mark(o->button, o == u, NULL);
	}
	g_autoptr(GdkTexture) t = u && *u->icon ? gdk_texture_new_from_filename(u->icon, NULL) : NULL;
	adw_avatar_set_custom_image(ADW_AVATAR(g->avatar), t ? GDK_PAINTABLE(t) : NULL);
	adw_avatar_set_text(ADW_AVATAR(g->avatar), u ? title_of(u) : NULL);
	gtk_label_set_text(GTK_LABEL(g->name), u ? title_of(u) : _("Another account"));
	gtk_widget_set_visible(g->login, !u);
	gtk_widget_set_visible(g->password, !u || u->password);
	/* The focus goes there, and the name above is then not read. */
	g_autofree char *whose = u ? g_strdup_printf(_("Password for %s"), title_of(u)) : g_strdup(_("Password"));
	g_autofree char *enter = u ? g_strdup_printf(_("Log in as %s"), title_of(u)) : g_strdup(_("Log in"));
	andesite_label(g->password, whose);
	andesite_label(g->go, enter);
	idle_hint(g);
	focus_widget(g, !u ? g->login : u->password ? g->password : g->go);
}

static void login(Greeter *g);
static void retry_if_asked(Greeter *g);

static void login_done(GObject *source, GAsyncResult *result, gpointer data)
{
	Greeter *g = data;
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) reply = sessiond_call_finish(result, &error);
	if (reply) { /* the session starts when this program has ended */
		g_application_quit(g_application_get_default());
		return;
	}
	set_busy(g, FALSE);
	hint(g, error->message, TRUE);
	focus_widget(g, gtk_widget_get_visible(g->password) ? g->password : g->go);
	retry_if_asked(g);
}

static void login(Greeter *g)
{
	const char *name = g->current ? g->current->name : gtk_editable_get_text(GTK_EDITABLE(g->login));
	const char *password = gtk_editable_get_text(GTK_EDITABLE(g->password));
	if (g->busy) {
		if (*password)
			g->retry = TRUE;
		return;
	}
	if (!*name) {
		if (gtk_widget_get_visible(g->login))
			gtk_widget_grab_focus(g->login);
		else if (*password)
			g->retry = TRUE; /* tried before the account list arrived */
		return;
	}
	set_busy(g, TRUE);
	hint(g, NULL, FALSE);
	sessiond_call(NULL, login_done, g, "login", name, password,
		      g->session ? g->session : "", NULL);
	/* Whatever is typed from now on is the next password, while this one is checked. */
	gtk_editable_set_text(GTK_EDITABLE(g->password), "");
	focus_widget(g, gtk_widget_get_visible(g->password) ? g->password : g->go);
}

/* An Enter pressed while the list loaded or a wrong password was checked is the next try. */
static void retry_if_asked(Greeter *g)
{
	if (!g->retry)
		return;
	g->retry = FALSE;
	if (gtk_widget_get_visible(g->password) && *gtk_editable_get_text(GTK_EDITABLE(g->password)))
		login(g);
}

static void person_clicked(GtkButton *b, Greeter *g) { select_user(g, g_object_get_data(G_OBJECT(b), "user")); }

static GtkWidget *person_button(Greeter *g, User *u)
{
	const char *title = u ? title_of(u) : _("Another account");
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *b = andesite_option_new(title);
	GtkWidget *a = adw_avatar_new(32, u ? title : NULL, u != NULL), *l = gtk_label_new(title);
	g_autoptr(GdkTexture) t = u && *u->icon ? gdk_texture_new_from_filename(u->icon, NULL) : NULL;
	if (t)
		adw_avatar_set_custom_image(ADW_AVATAR(a), GDK_PAINTABLE(t));
	gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
	gtk_label_set_max_width_chars(GTK_LABEL(l), 24);
	gtk_box_append(GTK_BOX(box), a);
	gtk_box_append(GTK_BOX(box), l);
	gtk_button_set_child(GTK_BUTTON(b), box);
	gtk_widget_add_css_class(b, "person");
	g_object_set_data(G_OBJECT(b), "user", u);
	g_signal_connect(b, "clicked", G_CALLBACK(person_clicked), g);
	return b;
}

static void users_done(GObject *source, GAsyncResult *result, gpointer data)
{
	Greeter *g = data;
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) r = sessiond_call_finish(result, &error);
	User *first = NULL;
	for (guint i = 0; r && g_strv_length(r + i) >= 5; i += 5) {
		User *u = g_new0(User, 1);
		u->name = g_strdup(r[i]), u->full = g_utf8_make_valid(r[i + 1], -1), u->icon = g_strdup(r[i + 3]);
		u->password = !g_str_equal(r[i + 4], "none");
		g_ptr_array_add(g->users, u);
		if (!first || (g->last_user && g_str_equal(u->name, g->last_user)))
			first = u;
	}
	/* One account needs no list. */
	if (g->users->len > 1) {
		for (guint i = 0; i < g->users->len && i < 8; i++) {
			User *u = g->users->pdata[i];
			u->button = person_button(g, u);
			gtk_box_append(GTK_BOX(g->people), u->button);
		}
		if (g->users->len > 8)
			gtk_box_append(GTK_BOX(g->people), person_button(g, NULL));
	}
	select_user(g, first);
	if (error)
		hint(g, error->message, TRUE);
	retry_if_asked(g);
}

static void status_done(GObject *source, GAsyncResult *result, gpointer data)
{
	Greeter *g = data;
	g_auto(GStrv) r = sessiond_call_finish(result, NULL);
	if (r && g_strv_length(r) >= 3) {
		if (*r[0]) {
			AdwDialog *d = adw_alert_dialog_new(_("The last session ended with a problem"), r[0]);
			adw_alert_dialog_add_response(ADW_ALERT_DIALOG(d), "ok", _("OK"));
			adw_dialog_present(d, GTK_WIDGET(g->window));
		}
		g->last_user = g_strdup(r[1]);
		if (*r[2])
			for (guint i = 0; i + 1 < g->sessions->len; i += 2)
				if (g_str_equal(g->sessions->pdata[i], r[2])) {
					g_free(g->session);
					g->session = g_strdup(r[2]);
				}
	}
	sessiond_call(NULL, users_done, g, "users", NULL);
}

/* --- bar: keyboard, session, power ------------------------------------------ */

static void power_done(GObject *source, GAsyncResult *result, gpointer data)
{
	g_autoptr(GError) error = NULL;
	g_auto(GStrv) r = sessiond_call_finish(result, &error);
	if (!r)
		hint(data, error->message, TRUE);
}

static void power(GSimpleAction *action, GVariant *param, gpointer data)
{
	sessiond_call(NULL, power_done, data, g_action_get_name(G_ACTION(action)), NULL);
}

static void session_action(GSimpleAction *action, GVariant *param, gpointer data)
{
	Greeter *g = data;
	g_free(g->session);
	g->session = g_variant_dup_string(param, NULL);
	g_simple_action_set_state(action, param);
}

static int by_title(gconstpointer a, gconstpointer b) { return g_utf8_collate(*(char *const *)a, *(char *const *)b); }

static void load_sessions(Greeter *g)
{
	const char *dir = "/usr/share/wayland-sessions";
	g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	const char *n;
	g->sessions = g_ptr_array_new_with_free_func(g_free);
	while (d && (n = g_dir_read_name(d)))
		if (g_str_has_suffix(n, ".desktop"))
			g_ptr_array_add(names, g_strndup(n, strlen(n) - 8));
	g_ptr_array_sort(names, by_title);
	for (guint i = 0; i < names->len; i++) {
		g_autoptr(GKeyFile) k = g_key_file_new();
		g_autofree char *path = g_strdup_printf("%s/%s.desktop", dir, (char *)names->pdata[i]);
		if (!g_key_file_load_from_file(k, path, 0, NULL) || g_key_file_get_boolean(k, "Desktop Entry", "Hidden", NULL))
			continue;
		char *title = g_key_file_get_locale_string(k, "Desktop Entry", "Name", NULL, NULL);
		g_ptr_array_add(g->sessions, g_strdup(names->pdata[i]));
		g_ptr_array_add(g->sessions, title ? title : g_strdup(names->pdata[i]));
	}
}

static GtkWidget *menu_button(const char *icon, const char *tooltip, GMenu *menu)
{
	GtkWidget *b = gtk_menu_button_new();
	gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(b), icon);
	gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(b), G_MENU_MODEL(menu));
	gtk_menu_button_set_direction(GTK_MENU_BUTTON(b), GTK_ARROW_UP);
	gtk_widget_set_tooltip_text(b, tooltip);
	return b;
}

static GtkWidget *make_bar(Greeter *g)
{
	GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_add_css_class(bar, "bar");
	gtk_widget_set_halign(bar, GTK_ALIGN_END);
	gtk_widget_set_valign(bar, GTK_ALIGN_END);
	gtk_widget_set_margin_end(bar, 24);
	gtk_widget_set_margin_bottom(bar, 24);

	const GActionEntry entries[] = { { .name = "suspend", .activate = power }, { .name = "reboot", .activate = power },
					 { .name = "poweroff", .activate = power } };
	g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
	g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), g);
	gtk_widget_insert_action_group(GTK_WIDGET(g->window), "g", G_ACTION_GROUP(group));

	/* The layout of the system; the compositor switches between several with Alt+Shift. */
	const char *layout = g_getenv("XKB_DEFAULT_LAYOUT");
	if (layout && *layout) {
		g_autofree char *up = g_ascii_strup(layout, -1);
		g_strdelimit(up, ",", ' ');
		GtkWidget *l = gtk_label_new(up);
		gtk_widget_set_tooltip_text(l, strchr(layout, ',') ? _("Keyboard layouts; Alt+Shift switches") : _("Keyboard layout"));
		gtk_widget_set_margin_end(l, 8);
		gtk_box_append(GTK_BOX(bar), l);
	}
	if (g->sessions->len > 2) {
		g_autoptr(GMenu) m = g_menu_new();
		g_autoptr(GSimpleAction) a = g_simple_action_new_stateful("session", G_VARIANT_TYPE_STRING,
			g_variant_new_string(g->session ? g->session : "andesite"));
		g_signal_connect(a, "activate", G_CALLBACK(session_action), g);
		g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(a));
		for (guint i = 0; i + 1 < g->sessions->len; i += 2) {
			g_autoptr(GMenuItem) item = g_menu_item_new(g->sessions->pdata[i + 1], NULL);
			g_menu_item_set_action_and_target(item, "g.session", "s", g->sessions->pdata[i]);
			g_menu_append_item(m, item);
		}
		gtk_box_append(GTK_BOX(bar), menu_button("emblem-system-symbolic", _("Session"), m));
	}
	g_autoptr(GMenu) m = g_menu_new();
	g_autofree char *states = NULL;
	if (g_file_get_contents("/sys/power/state", &states, NULL, NULL) && strstr(states, "mem"))
		g_menu_append(m, _("Sleep"), "g.suspend");
	g_menu_append(m, _("Restart"), "g.reboot");
	g_menu_append(m, _("Power off"), "g.poweroff");
	gtk_box_append(GTK_BOX(bar), menu_button("system-shutdown-symbolic", _("Power"), m));
	return bar;
}

/* --- window ------------------------------------------------------------------- */

static gboolean tick(gpointer data)
{
	Greeter *g = data;
	g_autoptr(GDateTime) now = g_date_time_new_now_local();
	g_autofree char *t = g_date_time_format(now, "%H:%M"), *d = g_date_time_format(now, "%A, %-e %B");
	gtk_label_set_text(GTK_LABEL(g->clock), t);
	gtk_label_set_text(GTK_LABEL(g->date), d);
	return G_SOURCE_CONTINUE;
}

static void caps_changed(GdkDevice *kbd, GParamSpec *p, Greeter *g)
{
	gboolean on = gdk_device_get_caps_lock_state(kbd);
	if (on != g->caps) {
		g->caps = on;
		idle_hint(g);
	}
}

static gboolean key_pressed(GtkEventControllerKey *c, guint key, guint code, GdkModifierType mods, Greeter *g)
{
	if (key == GDK_KEY_Escape && !g->busy) {
		gtk_editable_set_text(GTK_EDITABLE(g->password), "");
		idle_hint(g);
	}
	return FALSE;
}

/* Decode the login background in a worker: a slow or network-backed picture
 * must not hold up the window, and the dark background stays until it is ready. */
typedef struct {
	char *path;
	GWeakRef picture;
} BackgroundLoad;

static void background_free(gpointer data)
{
	BackgroundLoad *load = data;
	g_weak_ref_clear(&load->picture);
	g_free(load->path);
	g_free(load);
}

static void background_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
	BackgroundLoad *load = data;
	if (g_task_return_error_if_cancelled(task))
		return;
	g_autoptr(GError) error = NULL;
	GdkTexture *texture = gdk_texture_new_from_filename(load->path, &error);
	if (texture)
		g_task_return_pointer(task, texture, g_object_unref);
	else
		g_task_return_error(task, g_steal_pointer(&error));
}

static void background_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
	GTask *task = G_TASK(result);
	BackgroundLoad *load = g_task_get_task_data(task);
	g_autoptr(GError) error = NULL;
	g_autoptr(GdkTexture) texture = g_task_propagate_pointer(task, &error);
	g_autoptr(GtkWidget) picture = g_weak_ref_get(&load->picture);
	if (texture && picture && GTK_IS_PICTURE(picture))
		gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
}

static const char *background_path(void)
{
	const char *files[] = { g_getenv("ANDESITE_BACKGROUND"), "/usr/share/andesite/greeter/background.png",
				"/usr/share/backgrounds/andesite/default-dark.png" };
	for (guint i = 0; i < G_N_ELEMENTS(files); i++)
		if (files[i] && g_file_test(files[i], G_FILE_TEST_EXISTS))
			return files[i];
	return NULL;
}

static void background_start(Greeter *g, GtkWidget *picture)
{
	const char *path = background_path();
	if (!path || !g->background_cancel)
		return;
	BackgroundLoad *load = g_new0(BackgroundLoad, 1);
	load->path = g_strdup(path);
	g_weak_ref_init(&load->picture, G_OBJECT(picture));
	g_autoptr(GTask) task = g_task_new(NULL, g->background_cancel, background_loaded, NULL);
	g_task_set_task_data(task, load, background_free);
	g_task_run_in_thread(task, background_thread);
}

static GtkWidget *background(Greeter *g)
{
	GtkWidget *p = gtk_picture_new();
	gtk_picture_set_content_fit(GTK_PICTURE(p), GTK_CONTENT_FIT_COVER);
	g->background = p;
	background_start(g, p);
	return p;
}

static void background_stop(GtkWidget *w, Greeter *g)
{
	if (g->background_cancel) {
		g_cancellable_cancel(g->background_cancel);
		g_clear_object(&g->background_cancel);
	}
}

static GtkWidget *label(const char *css, GtkWidget *box)
{
	GtkWidget *l = gtk_label_new(NULL);
	gtk_widget_add_css_class(l, css);
	gtk_label_set_wrap(GTK_LABEL(l), TRUE);
	gtk_label_set_justify(GTK_LABEL(l), GTK_JUSTIFY_CENTER);
	gtk_box_append(GTK_BOX(box), l);
	return l;
}

static gboolean focus_first(gpointer data)
{
	Greeter *g = data;
	g->focus_idle = 0;
	if (g->current)
		focus_widget(g, g->current->password ? g->password : g->go);
	else if (gtk_widget_get_visible(g->login))
		focus_widget(g, g->login);
	else
		focus_widget(g, g->password);
	return G_SOURCE_REMOVE;
}

static void mapped(GtkWidget *w, Greeter *g)
{
	/* The field takes keys from the first frame, before the login service answers. */
	g->focus_idle = g_idle_add(focus_first, g);
	tick(g);
	g->clock_timer = g_timeout_add_seconds(5, tick, g);
	GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(w));
	GdkDevice *kbd = seat ? gdk_seat_get_keyboard(seat) : NULL;
	if (kbd) {
		g->keyboard = g_object_ref(kbd);
		g_signal_connect(kbd, "notify::caps-lock-state", G_CALLBACK(caps_changed), g);
		caps_changed(kbd, NULL, g);
	}
}

static void unmapped(GtkWidget *w, Greeter *g)
{
	/* The window can close before the first idle or between clock ticks. */
	g_clear_handle_id(&g->focus_idle, g_source_remove);
	g_clear_handle_id(&g->clock_timer, g_source_remove);
	if (g->keyboard) {
		g_signal_handlers_disconnect_by_func(g->keyboard, caps_changed, g);
		g_clear_object(&g->keyboard);
	}
}

static void activate(GApplication *app, gpointer data)
{
	Greeter *g = data;
	GtkWidget *w = adw_application_window_new(GTK_APPLICATION(app));
	g->window = GTK_WINDOW(w);
	if (g->background_cancel)
		g_cancellable_cancel(g->background_cancel);
	g_clear_object(&g->background_cancel);
	g->background_cancel = g_cancellable_new();
	g->users = g_ptr_array_new_with_free_func(user_free);
	load_sessions(g);
	gtk_window_set_title(g->window, _("Log in"));
	gtk_window_set_decorated(g->window, FALSE);
	gtk_widget_add_css_class(w, "greeter");

	GtkWidget *over = gtk_overlay_new(), *shade = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_add_css_class(shade, "shade");
	gtk_overlay_set_child(GTK_OVERLAY(over), background(g));
	gtk_overlay_add_overlay(GTK_OVERLAY(over), shade);

	GtkWidget *top = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_halign(top, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(top, GTK_ALIGN_START);
	gtk_widget_set_margin_top(top, 48);
	g->clock = label("greeter-clock", top);
	gtk_widget_add_css_class(g->clock, "numeric");
	g->date = label("greeter-date", top);
	gtk_overlay_add_overlay(GTK_OVERLAY(over), top);

	GtkWidget *mid = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
	gtk_widget_set_halign(mid, GTK_ALIGN_CENTER);
	gtk_widget_set_valign(mid, GTK_ALIGN_CENTER);
	gtk_widget_set_margin_top(mid, 130);
	g->avatar = adw_avatar_new(112, NULL, TRUE);
	gtk_box_append(GTK_BOX(mid), g->avatar);
	g->name = label("greeter-name", mid);
	g->login = gtk_entry_new();
	gtk_widget_add_css_class(g->login, "login-name");
	gtk_entry_set_placeholder_text(GTK_ENTRY(g->login), _("User name"));
	andesite_label(g->login, _("User name"));
	gtk_widget_set_visible(g->login, FALSE);
	gtk_box_append(GTK_BOX(mid), g->login);
	g->entry_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
	gtk_widget_set_halign(g->entry_row, GTK_ALIGN_CENTER);
	g->password = gtk_password_entry_new();
	gtk_widget_add_css_class(g->password, "password");
	gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(g->password), TRUE);
	g_object_set(g->password, "placeholder-text", _("Password"), "width-chars", 24, NULL);
	g->spinner = gtk_stack_new();
	GtkWidget *spin = gtk_spinner_new();
	gtk_spinner_start(GTK_SPINNER(spin));
	gtk_stack_add_named(GTK_STACK(g->spinner), gtk_image_new_from_icon_name("go-next-symbolic"), "go");
	gtk_stack_add_named(GTK_STACK(g->spinner), spin, "busy");
	g->go = gtk_button_new();
	gtk_button_set_child(GTK_BUTTON(g->go), g->spinner);
	gtk_widget_add_css_class(g->go, "suggested-action");
	gtk_widget_add_css_class(g->go, "go");
	gtk_widget_set_tooltip_text(g->go, _("Log in"));
	gtk_box_append(GTK_BOX(g->entry_row), g->password);
	gtk_box_append(GTK_BOX(g->entry_row), g->go);
	gtk_box_append(GTK_BOX(mid), g->entry_row);
	g->hint = label("greeter-hint", mid);
	gtk_label_set_max_width_chars(GTK_LABEL(g->hint), 48);
	gtk_overlay_add_overlay(GTK_OVERLAY(over), mid);
	g_signal_connect_swapped(g->password, "activate", G_CALLBACK(login), g);
	g_signal_connect_swapped(g->login, "activate", G_CALLBACK(gtk_widget_grab_focus), g->password);
	g_signal_connect_swapped(g->go, "clicked", G_CALLBACK(login), g);

	g->people = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
	gtk_widget_set_halign(g->people, GTK_ALIGN_START);
	gtk_widget_set_valign(g->people, GTK_ALIGN_END);
	gtk_widget_set_margin_start(g->people, 24);
	gtk_widget_set_margin_bottom(g->people, 24);
	gtk_overlay_add_overlay(GTK_OVERLAY(over), g->people);
	gtk_overlay_add_overlay(GTK_OVERLAY(over), make_bar(g));

	GtkEventController *keys = gtk_event_controller_key_new();
	g_signal_connect(keys, "key-pressed", G_CALLBACK(key_pressed), g);
	gtk_widget_add_controller(w, keys);
	g_signal_connect(w, "map", G_CALLBACK(mapped), g);
	g_signal_connect(w, "unmap", G_CALLBACK(unmapped), g);
	g_signal_connect(w, "destroy", G_CALLBACK(background_stop), g);
	adw_application_window_set_content(ADW_APPLICATION_WINDOW(w), over);
	gtk_window_fullscreen(g->window);
	gtk_window_present(g->window);
	sessiond_call(NULL, status_done, g, "status", NULL);
}

static void startup(GApplication *app, gpointer data)
{
	g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
	g_resources_register(greeter_get_resource());
	gtk_css_provider_load_from_resource(css, "/org/andesite/greeter/greeter.css");
	gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
						   GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
	/* The login screen is dark, whatever a user prefers. */
	adw_style_manager_set_color_scheme(adw_style_manager_get_default(), ADW_COLOR_SCHEME_FORCE_DARK);
}

int main(int argc, char **argv)
{
	static Greeter g;
	g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Greeter", G_APPLICATION_NON_UNIQUE);
	g_signal_connect(app, "startup", G_CALLBACK(startup), NULL);
	g_signal_connect(app, "activate", G_CALLBACK(activate), &g);
	return g_application_run(G_APPLICATION(app), argc, argv);
}
