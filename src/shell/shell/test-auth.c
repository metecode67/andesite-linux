/* Drive the real permission-prompt callbacks, with layer placement and D-Bus mocked. */
#include "auth.c"

typedef struct {
    const char *iface, *method;
    GVariant *params;
    GAsyncReadyCallback callback;
    gpointer data;
} Pending;

static GQueue calls = G_QUEUE_INIT;

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    Pending *p = g_new0(Pending, 1);
    *p = (Pending){ iface, method, params ? g_variant_ref_sink(params) : NULL, callback, data };
    g_queue_push_tail(&calls, p);
}

GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

static Pending *take_call(const char *iface, const char *method)
{
    Pending *p = g_queue_pop_head(&calls);
    g_assert_nonnull(p);
    g_assert_cmpstr(p->iface, ==, iface);
    g_assert_cmpstr(p->method, ==, method);
    return p;
}

static void answer(Pending *p, GVariant *result, GError *error)
{
    g_autoptr(GTask) task = g_task_new(NULL, NULL, NULL, NULL);
    if (error)
        g_task_return_error(task, error);
    else
        g_task_return_pointer(task, g_variant_ref_sink(result), (GDestroyNotify)g_variant_unref);
    p->callback(NULL, G_ASYNC_RESULT(task), p->data);
    g_clear_pointer(&p->params, g_variant_unref);
    g_free(p);
}

/* The prompt itself runs in GTK; only these environment boundaries are replaced. */
GtkWindow *layer_window_new(const char *name, const char *title, GtkLayerShellLayer layer, GdkMonitor *monitor)
{
    GtkWindow *w = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(w, title);
    return w;
}
void gtk_layer_set_anchor(GtkWindow *w, GtkLayerShellEdge edge, gboolean anchored) {}
void gtk_layer_set_exclusive_zone(GtkWindow *w, int zone) {}
void gtk_layer_set_keyboard_mode(GtkWindow *w, GtkLayerShellKeyboardMode mode) {}
void panels_close_all(void) {}
gboolean lock_is_locked(void) { return FALSE; }
void andesite_label(gpointer widget, const char *text) {}
void andesite_describe(gpointer widget, const char *text) {}
void andesite_say(gpointer widget, const char *text) {}
char *andesite_error_text(const GError *error) { return g_strdup(error->message); }
gboolean andesite_dict_bool(GVariant *dict, const char *key) { gboolean b = FALSE; g_variant_lookup(dict, key, "b", &b); return b; }
const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *s = "";
    g_variant_lookup(dict, key, "&s", &s);
    return s;
}

typedef struct { guint n; gboolean granted; } Outcome;

static void done(gboolean granted, gpointer data)
{
    Outcome *o = data;
    ++o->n;
    o->granted = granted;
}

static void users_ready(void)
{
    Pending *p = take_call("Users", "ListUsers");
    answer(p, g_variant_new("(@aa{sv})", g_variant_new_array(G_VARIANT_TYPE("a{sv}"), NULL, 0)), NULL);
    g_assert_nonnull(window);
}

static Pending *submit(const char *name)
{
    gtk_editable_set_text(GTK_EDITABLE(entry), "dummy");
    g_signal_emit_by_name(allow, "clicked");
    Pending *p = take_call("Auth", "UnlockFor");
    const char *bus, *admin, *password;
    g_variant_get(p->params, "(&s&s&s)", &bus, &admin, &password);
    g_assert_cmpstr(bus, ==, name);
    g_assert_cmpstr(password, ==, "dummy");
    return p;
}

static void test_pending_retry(void)
{
    Outcome first = {0}, second = {0};
    auth_ask(":1.1", "First", NULL, "First request", done, &first);
    users_ready();
    auth_ask(":1.2", "Second", NULL, "Second request", done, &second);
    Pending *p = submit(":1.1");
    g_assert_false(gtk_widget_get_sensitive(entry));
    g_assert_false(gtk_widget_get_sensitive(allow));
    g_assert_false(gtk_widget_get_sensitive(deny));
    /* Explicit signal emission exercises duplicate-submit protection independently of widget sensitivity. */
    g_signal_emit_by_name(entry, "activate");
    g_signal_emit_by_name(allow, "clicked");
    g_signal_emit_by_name(deny, "clicked");
    g_assert_true(on_key(NULL, GDK_KEY_Escape, 0, 0, NULL));
    g_assert_true(g_queue_is_empty(&calls));
    g_assert_cmpuint(first.n, ==, 0);
    g_assert_cmpuint(second.n, ==, 0);

    answer(p, NULL, g_dbus_error_new_for_dbus_error("org.andesite.Error.AuthFailed", "Wrong password"));
    g_assert_true(gtk_widget_get_sensitive(entry));
    g_assert_true(gtk_widget_get_sensitive(allow));
    g_assert_true(gtk_widget_get_sensitive(deny));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "");
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(error_label)), ==, "That password is not right.");
    g_assert_false(gtk_spinner_get_spinning(GTK_SPINNER(spinner)));
    p = submit(":1.1");
    answer(p, g_variant_new("()"), NULL);
    g_assert_cmpuint(first.n, ==, 1);
    g_assert_true(first.granted);

    users_ready();
    g_signal_emit_by_name(deny, "clicked");
    g_assert_cmpuint(second.n, ==, 1);
    g_assert_false(second.granted);
    g_assert_null(current);
    g_assert_null(window);
    g_assert_true(g_queue_is_empty(&calls));
}

/* Force a prompt teardown while the first request is pending (e.g. future shutdown logic).
 * Its late answer must neither finish the replacement prompt nor touch its widgets. */
static void test_late_reply(void)
{
    Outcome first = {0}, second = {0};
    auth_ask(":1.3", "First", NULL, "First request", done, &first);
    users_ready();
    Pending *p = submit(":1.3");
    auth_ask(":1.4", "Second", NULL, "Second request", done, &second);
    finish(FALSE);
    g_assert_cmpuint(first.n, ==, 1);
    g_assert_false(first.granted);
    users_ready();
    g_assert_true(p->data != current);
    answer(p, g_variant_new("()"), NULL);
    g_assert_cmpuint(first.n, ==, 1);
    g_assert_cmpuint(second.n, ==, 0);
    g_assert_true(gtk_widget_get_sensitive(entry));
    g_assert_true(on_key(NULL, GDK_KEY_Escape, 0, 0, NULL));
    g_assert_cmpuint(second.n, ==, 1);
    g_assert_false(second.granted);
    g_assert_null(current);
    g_assert_null(window);
    g_assert_true(g_queue_is_empty(&calls));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    gtk_init();
    g_test_add_func("/auth/pending-retry", test_pending_retry);
    g_test_add_func("/auth/late-reply", test_late_reply);
    int status = g_test_run();
    g_clear_pointer(&admins, g_ptr_array_unref);
    return status;
}
