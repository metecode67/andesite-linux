/* Users actions stay attached to the page and account across reloads. */
#include "page-users.c"
#include <stdarg.h>
#include <setjmp.h>

typedef struct {
    char *method;
    GVariant *params;
    GAsyncReadyCallback callback;
    gpointer data;
} FakeCall;

static FakeCall calls[64];
static guint n_calls;
static GVariant *deliver_reply;
static GError *deliver_error;

static GtkWidget *toast_widget;
static char *toast_text;
static GtkWidget *run_widget;
static char *run_method, *run_account;
static gsize run_size;
static guint run_count;

static AndesiteSignalFunc users_changed;
static gpointer users_changed_data;

static void deliver_call(guint index, GVariant *reply, const char *error_text)
{
    FakeCall call = calls[index];
    calls[index] = (FakeCall){ 0 };
    deliver_reply = reply ? g_variant_ref(reply) : NULL;
    deliver_error = error_text ? g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, error_text) : NULL;
    gpointer result = &n_calls;
    call.callback(NULL, result, call.data);
    g_clear_pointer(&deliver_reply, g_variant_unref);
    g_clear_error(&deliver_error);
    g_free(call.method);
    if (call.params)
        g_variant_unref(call.params);
}

static int last_call(const char *method)
{
    for (int i = (int)n_calls - 1; i >= 0; i--)
        if (calls[i].method && g_str_equal(calls[i].method, method))
            return i;
    return -1;
}

static void reset_fixture(void)
{
    for (guint i = 0; i < n_calls; i++) {
        g_free(calls[i].method);
        g_clear_pointer(&calls[i].params, g_variant_unref);
    }
    n_calls = 0;
    g_clear_pointer(&deliver_reply, g_variant_unref);
    g_clear_error(&deliver_error);
    g_clear_pointer(&toast_text, g_free);
    toast_widget = NULL;
    g_clear_pointer(&run_method, g_free);
    g_clear_pointer(&run_account, g_free);
    run_widget = NULL;
    run_size = 0;
    run_count = 0;
    users_changed = NULL;
    users_changed_data = NULL;
}

/* --- Fake andesited and libandesite --------------------------------------- */

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface;
    (void)reason;
    (void)cancellable;
    g_assert_cmpuint(n_calls, <, G_N_ELEMENTS(calls));
    FakeCall *call = &calls[n_calls++];
    call->method = g_strdup(method);
    call->params = params ? g_variant_ref_sink(params) : NULL;
    call->callback = callback;
    call->data = data;
}

GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    if (deliver_error) {
        g_propagate_error(error, deliver_error);
        deliver_error = NULL;
        return NULL;
    }
    return deliver_reply ? g_variant_ref(deliver_reply) : NULL;
}

char *andesite_error_text(const GError *error)
{
    return error ? g_strdup(error->message) : NULL;
}

void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    g_free(toast_text);
    toast_text = g_strdup_vprintf(format, ap);
    va_end(ap);
    toast_widget = widget;
}

void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    (void)iface;
    (void)reason;
    run_count++;
    run_widget = widget;
    g_free(run_method);
    run_method = g_strdup(method);
    g_autoptr(GVariant) value = params ? g_variant_ref_sink(params) : NULL;
    if (value && g_variant_is_of_type(value, G_VARIANT_TYPE("(say)")) && g_str_equal(method, "SetIcon")) {
        g_autofree char *name = NULL;
        GVariant *bytes = NULL;
        g_variant_get(value, "(s@ay)", &name, &bytes);
        g_free(run_account);
        run_account = g_strdup(name);
        run_size = bytes ? g_variant_get_size(bytes) : 0;
        g_clear_pointer(&bytes, g_variant_unref);
    }
}

void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                        AndesiteSignalFunc fn, gpointer user_data)
{
    (void)lifetime;
    if (g_str_equal(iface, "Users") && g_str_equal(signal, "UsersChanged")) {
        users_changed = fn;
        users_changed_data = user_data;
    }
}

const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *value = "";
    g_variant_lookup(dict, key, "&s", &value);
    return value;
}

gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean value = FALSE;
    g_variant_lookup(dict, key, "b", &value);
    return value;
}

gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
    (void)iface;
    (void)prop;
    return fallback;
}

char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    (void)iface;
    (void)prop;
    return g_strdup(fallback);
}

GSettings *andesite_settings(void) { return NULL; }
gboolean andesite_system_available(void) { return FALSE; }
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{
    (void)iface;
    (void)lifetime;
    (void)fn;
    (void)user_data;
}
void andesite_label(gpointer widget, const char *text) { (void)widget; (void)text; }
void andesite_describe(gpointer widget, const char *text) { (void)widget; (void)text; }

/* --- Fixtures -------------------------------------------------------------- */

static GVariant *users_reply(gboolean admin, gboolean autologin)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    g_variant_builder_open(&list, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&list, "{sv}", "name", g_variant_new_string("ben"));
    g_variant_builder_add(&list, "{sv}", "full_name", g_variant_new_string("Ben"));
    g_variant_builder_add(&list, "{sv}", "admin", g_variant_new_boolean(admin));
    g_variant_builder_add(&list, "{sv}", "autologin", g_variant_new_boolean(autologin));
    g_variant_builder_add(&list, "{sv}", "has_password", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&list, "{sv}", "icon", g_variant_new_string(""));
    g_variant_builder_close(&list);
    return g_variant_ref_sink(g_variant_new("(@aa{sv})", g_variant_builder_end(&list)));
}

static GtkWidget *find_switch(GtkWidget *widget, const char *title)
{
    if (ADW_IS_SWITCH_ROW(widget) &&
        g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)), title) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_switch(child, title);
        if (found)
            return found;
    }
    return NULL;
}

static void pump(guint milliseconds)
{
    gint64 end = g_get_monotonic_time() + (gint64)milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

static void write_test_png(const char *path, int width, int height)
{
    FILE *file = g_fopen(path, "wb");
    g_assert_nonnull(file);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    g_assert_nonnull(png);
    png_infop info = png_create_info_struct(png);
    g_assert_nonnull(info);
    if (setjmp(png_jmpbuf(png)))
        g_assert_not_reached();
    png_init_io(png, file);
    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    guchar *row = g_malloc((gsize)width * 3);
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            row[3 * x] = (guchar)(x + y);
            row[3 * x + 1] = (guchar)(x * 3);
            row[3 * x + 2] = (guchar)(y * 5);
        }
        png_write_row(png, row);
    }
    g_free(row);
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    fclose(file);
}

static GtkWidget *open_page(GtkWidget **window, gboolean admin)
{
    reset_fixture();
    *window = gtk_window_new();
    gtk_window_set_default_size(GTK_WINDOW(*window), 800, 600);
    GtkWidget *page = page_users_new();
    gtk_window_set_child(GTK_WINDOW(*window), page);
    gtk_window_present(GTK_WINDOW(*window));
    pump(30);
    g_assert_cmpuint(n_calls, ==, 1);
    g_assert_cmpstr(calls[0].method, ==, "ListUsers");
    g_autoptr(GVariant) initial = users_reply(admin, FALSE);
    deliver_call(0, initial, NULL);
    pump(30);
    return page;
}

static void test_failed_admin_after_reload(void)
{
    GtkWidget *window = NULL;
    GtkWidget *page = open_page(&window, FALSE);
    GtkWidget *admin = find_switch(page, "Administrator");
    g_assert_nonnull(admin);
    g_assert_false(adw_switch_row_get_active(ADW_SWITCH_ROW(admin)));
    adw_switch_row_set_active(ADW_SWITCH_ROW(admin), TRUE);
    g_assert_cmpuint(n_calls, ==, 2);
    g_assert_cmpstr(calls[1].method, ==, "SetAdmin");

    /* Another action reloads the rows while SetAdmin is pending. */
    g_assert_nonnull(users_changed);
    users_changed(NULL, users_changed_data);
    int reload = last_call("ListUsers");
    g_assert_cmpint(reload, ==, 2);
    g_autoptr(GVariant) during = users_reply(TRUE, FALSE);
    deliver_call((guint)reload, during, NULL);
    pump(20);
    admin = find_switch(page, "Administrator");
    g_assert_nonnull(admin);
    g_assert_true(adw_switch_row_get_active(ADW_SWITCH_ROW(admin)));
    g_assert_true(toast_widget == NULL);

    deliver_call(1, NULL, "cannot change administrator");
    g_assert_nonnull(toast_widget);
    g_assert_true(toast_widget == page);
    g_assert_cmpstr(toast_text, ==, "cannot change administrator");
    reload = last_call("ListUsers");
    g_assert_cmpint(reload, ==, 3);
    g_autoptr(GVariant) after = users_reply(FALSE, FALSE);
    deliver_call((guint)reload, after, NULL);
    pump(20);
    admin = find_switch(page, "Administrator");
    g_assert_nonnull(admin);
    g_assert_false(adw_switch_row_get_active(ADW_SWITCH_ROW(admin)));

    gtk_window_destroy(GTK_WINDOW(window));
    pump(20);
    reset_fixture();
}

static void test_picture_applied_after_reload(void)
{
    GtkWidget *window = NULL;
    GtkWidget *page = open_page(&window, FALSE);

    g_autofree char *dir = g_dir_make_tmp("andesite-users-picture-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *path = g_build_filename(dir, "large.png", NULL);
    write_test_png(path, 1200, 1200);

    Picture *picture = g_new0(Picture, 1);
    g_weak_ref_init(&picture->page, page);
    picture->name = g_strdup("ben");
    picture->cancel = g_cancellable_new();
    picture_file_ready(picture, path);
    picture_free(picture);

    /* The account rows reload and destroy the old avatar while the worker runs. */
    g_assert_nonnull(users_changed);
    users_changed(NULL, users_changed_data);
    int reload = last_call("ListUsers");
    g_assert_cmpint(reload, ==, 1);
    g_autoptr(GVariant) during = users_reply(FALSE, FALSE);
    deliver_call((guint)reload, during, NULL);
    g_assert_true(run_count == 0);

    gint64 deadline = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (!run_count && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    g_assert_cmpuint(run_count, ==, 1);
    g_assert_cmpstr(run_method, ==, "SetIcon");
    g_assert_cmpstr(run_account, ==, "ben");
    g_assert_true(run_widget == page);
    g_assert_cmpuint(run_size, >, 0);

    g_unlink(path);
    g_rmdir(dir);
    gtk_window_destroy(GTK_WINDOW(window));
    pump(20);
    reset_fixture();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/settings/users/failed-admin-after-reload", test_failed_admin_after_reload);
    g_test_add_func("/settings/users/picture-after-reload", test_picture_applied_after_reload);
    return g_test_run();
}
