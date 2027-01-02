/* Exercise the login screen with a stand-in for andesite-sessiond, so that
 * replies arrive when the test chooses and the password field can be checked
 * while the login service is busy. */
#define main greeter_main
#include "main.c"
#undef main

#include <stdarg.h>

GResource *greeter_get_resource(void) { return NULL; }

typedef struct {
	GTask *task;
	GAsyncReadyCallback callback;
	gpointer user_data;
	char **args;
	gboolean answered;
} FakeCall;

static GPtrArray *calls;

static void call_free(gpointer p)
{
	FakeCall *c = p;
	g_clear_object(&c->task);
	g_strfreev(c->args);
	g_free(c);
}

static FakeCall *call_at(guint i)
{
	g_assert_cmpuint(i, <, calls->len);
	return g_ptr_array_index(calls, i);
}

static const char *call_arg(FakeCall *c, guint i)
{
	guint n = g_strv_length(c->args);
	g_assert_cmpuint(i, <, n);
	return c->args[i];
}

void sessiond_call(GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data, const char *command, ...)
{
	FakeCall *c = g_new0(FakeCall, 1);
	g_autoptr(GStrvBuilder) b = g_strv_builder_new();
	va_list ap;
	va_start(ap, command);
	for (const char *s = command; s; s = va_arg(ap, const char *))
		g_strv_builder_add(b, s);
	va_end(ap);
	c->args = g_strv_builder_end(b);
	c->callback = callback;
	c->user_data = user_data;
	c->task = g_task_new(NULL, cancellable, NULL, NULL);
	g_ptr_array_add(calls, c);
}

char **sessiond_call_finish(GAsyncResult *result, GError **error)
{
	return g_task_propagate_pointer(G_TASK(result), error);
}

static void answer(FakeCall *c, const char *error, ...)
{
	g_assert_false(c->answered);
	c->answered = TRUE;
	if (error) {
		g_task_return_new_error(c->task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s", error);
	} else {
		g_autoptr(GPtrArray) parts = g_ptr_array_new();
		va_list ap;
		va_start(ap, error);
		for (const char *s; (s = va_arg(ap, const char *));)
			g_ptr_array_add(parts, (gpointer)s);
		va_end(ap);
		char **reply = g_new0(char *, parts->len + 1);
		for (guint i = 0; i < parts->len; i++)
			reply[i] = g_strdup(parts->pdata[i]);
		g_task_return_pointer(c->task, reply, (GDestroyNotify)g_strfreev);
	}
	c->callback(G_OBJECT(c->task), G_ASYNC_RESULT(c->task), c->user_data);
}

static gboolean password_focused(Greeter *g)
{
	GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(g->window));
	GtkWidget *entry = GTK_WIDGET(g->password);
	return focus && (focus == entry || gtk_widget_is_ancestor(focus, entry));
}

static void assert_no_selection(Greeter *g)
{
	int start = -1, end = -1;
	gtk_editable_get_selection_bounds(GTK_EDITABLE(g->password), &start, &end);
	g_assert_cmpint(start, ==, end);
}

static void pump(void)
{
	gint64 end = g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND;
	while (g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
}

typedef struct { AdwApplication *app; Greeter g; } Screen;

static void open_screen(Screen *s)
{
	memset(s, 0, sizeof *s);
	if (!calls)
		calls = g_ptr_array_new_with_free_func(call_free);
	else
		g_ptr_array_set_size(calls, 0);
	static unsigned screens;
	g_autofree char *id = g_strdup_printf("org.andesite.TestGreeter%u", ++screens);
	s->app = adw_application_new(id, G_APPLICATION_NON_UNIQUE);
	g_assert_true(g_application_register(G_APPLICATION(s->app), NULL, NULL));
	activate(G_APPLICATION(s->app), &s->g);
	gint64 end = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
	while (!gtk_widget_get_mapped(GTK_WIDGET(s->g.window)) && g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(s->g.window)));
	pump();
}

static void close_screen(Screen *s)
{
	gtk_window_destroy(s->g.window);
	g_clear_object(&s->app);
	pump();
}

static void assert_window_callbacks(Greeter *g, gboolean active)
{
	GdkSeat *seat = gdk_display_get_default_seat(gdk_display_get_default());
	GdkDevice *kbd = seat ? gdk_seat_get_keyboard(seat) : NULL;
	g_assert_cmpint(g_main_context_find_source_by_user_data(NULL, g) != NULL, ==, active);
	if (kbd) {
		gulong id = g_signal_handler_find(kbd, G_SIGNAL_MATCH_FUNC | G_SIGNAL_MATCH_DATA,
						  0, 0, NULL, caps_changed, g);
		g_assert_cmpint(id != 0, ==, active);
	}
}

static void test_window_callbacks(void)
{
	Screen s;
	open_screen(&s);
	Greeter *g = &s.g;
	assert_window_callbacks(g, TRUE);
	gtk_widget_set_visible(GTK_WIDGET(g->window), FALSE);
	assert_window_callbacks(g, FALSE);

	/* Unmap before the first idle has a chance to set focus. */
	gtk_window_present(g->window);
	assert_window_callbacks(g, TRUE);
	gtk_widget_set_visible(GTK_WIDGET(g->window), FALSE);
	assert_window_callbacks(g, FALSE);

	gtk_window_present(g->window);
	pump();
	g_assert_true(password_focused(g));
	close_screen(&s);
	assert_window_callbacks(g, FALSE);
}

static void answer_status(FakeCall *c, const char *last_user)
{
	answer(c, NULL, "", last_user, "andesite", NULL);
}

static void answer_users(FakeCall *c, const char *name, const char *full, const char *pw)
{
	answer(c, NULL, name, full, "1000", "", pw, "guest", "Guest", "1001", "", "none", NULL);
}

static void test_startup_takes_typing_at_once(void)
{
	Screen s;
	open_screen(&s);
	Greeter *g = &s.g;

	/* The field is focused before the login service has answered anything. */
	g_assert_cmpuint(calls->len, ==, 1);
	g_assert_cmpstr(call_arg(call_at(0), 0), ==, "status");
	g_assert_true(gtk_widget_get_visible(g->password));
	g_assert_true(password_focused(g));

	/* Typing on the login screen before the list arrives is kept. */
	gtk_editable_set_text(GTK_EDITABLE(g->password), "secret");
	answer_status(call_at(0), "ada");
	g_assert_cmpuint(calls->len, ==, 2);
	g_assert_cmpstr(call_arg(call_at(1), 0), ==, "users");
	g_assert_true(g->current == NULL);
	answer_users(call_at(1), "ada", "Ada Lovelace", "password");
	g_assert_true(g->current == g->users->pdata[0]);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "secret");
	g_assert_true(password_focused(g));
	assert_no_selection(g); /* the next key continues the password */

	/* Choosing another account clears the password. */
	User *other = g->users->pdata[1];
	select_user(g, other);
	g_assert_true(g->current == other);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "");
	g_assert_false(gtk_widget_get_visible(g->password)); /* guest needs none */
	select_user(g, g->users->pdata[0]);
	g_assert_true(gtk_widget_get_visible(g->password));
	/* Switching from "another account" to a listed one clears the password too. */
	select_user(g, NULL);
	gtk_editable_set_text(GTK_EDITABLE(g->password), "other");
	select_user(g, g->users->pdata[0]);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "");
	close_screen(&s);
}

static void test_wrong_password_keeps_quick_typing(void)
{
	Screen s;
	open_screen(&s);
	Greeter *g = &s.g;
	answer_status(call_at(0), "ada");
	answer_users(call_at(1), "ada", "Ada Lovelace", "password");
	g_assert_true(g->current == g->users->pdata[0]);

	gtk_editable_set_text(GTK_EDITABLE(g->password), "wrong");
	g_signal_emit_by_name(g->password, "activate");
	g_assert_cmpuint(calls->len, ==, 3);
	FakeCall *first = call_at(2);
	g_assert_cmpstr(call_arg(first, 0), ==, "login");
	g_assert_cmpstr(call_arg(first, 1), ==, "ada");
	g_assert_cmpstr(call_arg(first, 2), ==, "wrong");
	/* The field is empty for the next try, sensitive and still focused. */
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "");
	g_assert_true(gtk_widget_get_sensitive(g->password));
	g_assert_true(gtk_widget_get_sensitive(g->entry_row));
	g_assert_true(password_focused(g));

	/* Type the next password and press Enter before the wrong one is answered. */
	gtk_editable_set_text(GTK_EDITABLE(g->password), "right");
	g_signal_emit_by_name(g->password, "activate");
	g_assert_cmpuint(calls->len, ==, 3);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "right");

	answer(first, "The password is wrong. Please try again.");
	/* The queued attempt went out at once, with the password that was typed. */
	g_assert_cmpuint(calls->len, ==, 4);
	FakeCall *second = call_at(3);
	g_assert_cmpstr(call_arg(second, 0), ==, "login");
	g_assert_cmpstr(call_arg(second, 1), ==, "ada");
	g_assert_cmpstr(call_arg(second, 2), ==, "right");
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "");
	g_assert_true(gtk_widget_get_sensitive(g->password));

	/* Typing while busy without Enter is kept after the error, and not sent. */
	gtk_editable_set_text(GTK_EDITABLE(g->password), "later");
	answer(second, "The password is wrong. Please try again.");
	g_assert_cmpuint(calls->len, ==, 4);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "later");
	g_assert_true(gtk_widget_get_sensitive(g->password));
	assert_no_selection(g);
	g_assert_true(password_focused(g));
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(g->hint)), ==, "The password is wrong. Please try again.");

	g_signal_emit_by_name(g->password, "activate");
	g_assert_cmpuint(calls->len, ==, 5);
	g_assert_cmpstr(call_arg(call_at(4), 2), ==, "later");
	close_screen(&s);
}

static void test_enter_before_users_load(void)
{
	Screen s;
	open_screen(&s);
	Greeter *g = &s.g;

	gtk_editable_set_text(GTK_EDITABLE(g->password), "early");
	g_signal_emit_by_name(g->password, "activate");
	g_assert_cmpuint(calls->len, ==, 1);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "early");
	g_assert_true(password_focused(g));

	answer_status(call_at(0), "ada");
	g_assert_cmpuint(calls->len, ==, 2); /* the account is not known yet */
	answer_users(call_at(1), "ada", "Ada Lovelace", "password");
	g_assert_cmpuint(calls->len, ==, 3);
	g_assert_cmpstr(call_arg(call_at(2), 0), ==, "login");
	g_assert_cmpstr(call_arg(call_at(2), 1), ==, "ada");
	g_assert_cmpstr(call_arg(call_at(2), 2), ==, "early");
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(g->password)), ==, "");
	g_assert_true(gtk_widget_get_sensitive(g->password));
	g_assert_true(password_focused(g));

	answer(call_at(2), "The password is wrong. Please try again.");
	g_assert_cmpuint(calls->len, ==, 3);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(g->hint)), ==, "The password is wrong. Please try again.");
	g_assert_true(password_focused(g));
	close_screen(&s);
}

static void test_pending_status_reply_after_close_is_ignored(void)
{
	Screen s;
	open_screen(&s);
	g_assert_cmpuint(calls->len, ==, 1);
	close_screen(&s);
	/* A reply that was already on its way must not start the account request. */
	answer_status(call_at(0), "ada");
	g_assert_cmpuint(calls->len, ==, 1);
}

static void test_pending_login_reply_after_close_is_ignored(void)
{
	Screen s;
	open_screen(&s);
	Greeter *g = &s.g;
	answer_status(call_at(0), "ada");
	answer_users(call_at(1), "ada", "Ada Lovelace", "password");
	g_assert_true(g->current == g->users->pdata[0]);
	gtk_editable_set_text(GTK_EDITABLE(g->password), "wrong");
	g_signal_emit_by_name(g->password, "activate");
	g_assert_cmpuint(calls->len, ==, 3);
	FakeCall *login = call_at(2);
	close_screen(&s);
	/* The failed-login callback must not touch widgets of the closed window. */
	answer(login, "The password is wrong. Please try again.");
	g_assert_cmpuint(calls->len, ==, 3);
}

int main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	gtk_init();
	g_test_add_func("/greeter/window-callbacks", test_window_callbacks);
	g_test_add_func("/greeter/startup-takes-typing-at-once", test_startup_takes_typing_at_once);
	g_test_add_func("/greeter/enter-before-users-load", test_enter_before_users_load);
	g_test_add_func("/greeter/wrong-password-keeps-quick-typing", test_wrong_password_keeps_quick_typing);
	g_test_add_func("/greeter/status-reply-after-close", test_pending_status_reply_after_close_is_ignored);
	g_test_add_func("/greeter/login-reply-after-close", test_pending_login_reply_after_close_is_ignored);
	return g_test_run();
}
