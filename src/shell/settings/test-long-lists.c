/* The time zone and keyboard layout lists are long system files. Opening their
 * dialogs returns at once, the files are parsed in a thread, and the views only
 * build the rows on screen. */
#include "settings.h"

/* A small org.andesite.System1 service so the Time property watch runs in the
 * test instead of falling back to "no system bus". */
static GDBusConnection *service_bus;
static GDBusNodeInfo *properties_node;
static GMainContext *service_ctx;
static GMutex service_lock;
static GCond service_ready;
static GCond timezone_changed;
static gboolean service_started;
static char *service_timezone;
static guint timezone_set_calls;

static const char properties_xml[] =
    "<node>"
    " <interface name='org.freedesktop.DBus.Properties'>"
    "  <method name='Get'>"
    "   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/>"
    "  </method>"
    "  <method name='GetAll'>"
    "   <arg type='s' direction='in'/><arg type='a{sv}' direction='out'/>"
    "  </method>"
    "  <method name='Set'>"
    "   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='in'/>"
    "  </method>"
    " </interface>"
    " <interface name='org.andesite.System1.Time'>"
    "  <method name='SetTimezone'>"
    "   <arg type='s' direction='in'/>"
    "  </method>"
    " </interface>"
    "</node>";

static void emit_timezone_changed(const char *zone)
{
    GVariantBuilder changed, invalidated;
    g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&changed, "{sv}", "Timezone", g_variant_new_string(zone));
    g_variant_builder_init(&invalidated, G_VARIANT_TYPE("as"));
    GError *error = NULL;
    gboolean ok = g_dbus_connection_emit_signal(service_bus, NULL, "/org/andesite/System1",
        "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(sa{sv}as)", "org.andesite.System1.Time", &changed, &invalidated), &error);
    g_assert_no_error(error);
    g_assert_true(ok);
}

static void on_service_call(GDBusConnection *connection, const char *sender, const char *path,
                            const char *iface, const char *method, GVariant *params,
                            GDBusMethodInvocation *invocation, gpointer data)
{
    (void)connection; (void)sender; (void)path; (void)data;
    if (g_str_equal(iface, "org.andesite.System1.Time")) {
        if (!g_str_equal(method, "SetTimezone")) {
            g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", "Unknown method");
            return;
        }
        const char *zone;
        g_variant_get(params, "(&s)", &zone);
        g_mutex_lock(&service_lock);
        g_free(service_timezone);
        service_timezone = g_strdup(zone);
        timezone_set_calls++;
        g_cond_signal(&timezone_changed);
        g_mutex_unlock(&service_lock);
        g_dbus_method_invocation_return_value(invocation, NULL);
        emit_timezone_changed(zone);
        return;
    }
    if (!g_str_equal(iface, "org.freedesktop.DBus.Properties")) {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", "Unknown method");
        return;
    }
    if (g_str_equal(method, "GetAll")) {
        GVariantBuilder dict;
        g_variant_builder_init(&dict, G_VARIANT_TYPE("a{sv}"));
        g_mutex_lock(&service_lock);
        g_variant_builder_add(&dict, "{sv}", "Timezone", g_variant_new_string(service_timezone));
        g_mutex_unlock(&service_lock);
        g_variant_builder_add(&dict, "{sv}", "Ntp", g_variant_new_boolean(FALSE));
        g_variant_builder_add(&dict, "{sv}", "Synchronized", g_variant_new_boolean(FALSE));
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(a{sv})", &dict));
        return;
    }
    if (g_str_equal(method, "Get")) {
        const char *name, *prop;
        g_variant_get(params, "(&s&s)", &name, &prop);
        (void)name;
        if (g_str_equal(prop, "Timezone")) {
            g_mutex_lock(&service_lock);
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(v)", g_variant_new_string(service_timezone)));
            g_mutex_unlock(&service_lock);
            return;
        }
        if (g_str_equal(prop, "Ntp") || g_str_equal(prop, "Synchronized")) {
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(v)", g_variant_new_boolean(FALSE)));
            return;
        }
    }
    g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownProperty", "No property");
}

static gpointer service_thread(gpointer data)
{
    char *address = data;
    service_ctx = g_main_context_new();
    g_main_context_push_thread_default(service_ctx);
    GError *error = NULL;
    service_bus = g_dbus_connection_new_for_address_sync(address,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);
    g_assert_no_error(error);
    g_free(address);
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(service_bus, "org.freedesktop.DBus",
        "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", "org.andesite.System1", 0), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_no_error(error);
    guint result = 0;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
    properties_node = g_dbus_node_info_new_for_xml(properties_xml, &error);
    g_assert_no_error(error);
    static const GDBusInterfaceVTable vtable = { .method_call = on_service_call };
    for (guint i = 0; properties_node->interfaces[i]; i++) {
        g_dbus_connection_register_object(service_bus, "/org/andesite/System1", properties_node->interfaces[i],
                                          &vtable, NULL, NULL, &error);
        g_assert_no_error(error);
    }
    g_mutex_lock(&service_lock);
    service_started = TRUE;
    g_cond_signal(&service_ready);
    g_mutex_unlock(&service_lock);
    for (;;)
        g_main_context_iteration(service_ctx, TRUE);
    return NULL;
}

static void setup_service(void)
{
    const char *session = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    g_assert_nonnull(session);
    g_mutex_init(&service_lock);
    g_cond_init(&service_ready);
    g_cond_init(&timezone_changed);
    service_timezone = g_strdup("UTC");
    g_thread_unref(g_thread_new("fake-andesited", service_thread, g_strdup(session)));
    g_mutex_lock(&service_lock);
    while (!service_started)
        g_cond_wait(&service_ready, &service_lock);
    g_mutex_unlock(&service_lock);
}

static void set_timezone(const char *zone) { emit_timezone_changed(zone); }

static guint wait_timezone_set(char **zone)
{
    gint64 end = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    for (;;) {
        g_mutex_lock(&service_lock);
        guint calls = timezone_set_calls;
        if (calls) {
            if (zone)
                *zone = g_strdup(service_timezone);
            g_mutex_unlock(&service_lock);
            return calls;
        }
        g_mutex_unlock(&service_lock);
        if (g_get_monotonic_time() >= end) {
            if (zone)
                *zone = NULL;
            return 0;
        }
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

static gboolean wait_dialog_closed(AdwWindow *window, gint64 timeout_us)
{
    gint64 end = g_get_monotonic_time() + timeout_us;
    while (adw_window_get_visible_dialog(window) && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return adw_window_get_visible_dialog(window) == NULL;
}

static GtkWidget *find_widget(GtkWidget *widget, GType type)
{
    if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_widget(child, type);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *find_title(GtkWidget *widget, const char *title)
{
    if (ADW_IS_PREFERENCES_ROW(widget) && g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)), title) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_title(child, title);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *find_tooltip(GtkWidget *widget, const char *tip)
{
    if (GTK_IS_BUTTON(widget) && g_strcmp0(gtk_widget_get_tooltip_text(widget), tip) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_tooltip(child, tip);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *find_class(GtkWidget *widget, const char *css_class)
{
    if (gtk_widget_has_css_class(widget, css_class))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_class(child, css_class);
        if (found)
            return found;
    }
    return NULL;
}

static void run_for(gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

static void drain(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static gboolean wait_mapped(GtkWidget *widget, gboolean mapped)
{
    gint64 end = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (gtk_widget_get_mapped(widget) != mapped && g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    return gtk_widget_get_mapped(widget) == mapped;
}

static gboolean is_24h_clock(const char *text)
{
    int h = -1, m = -1, s = -1, n = 0;
    return sscanf(text, "%2d:%2d:%2d%n", &h, &m, &s, &n) == 3 &&
           n == (int)strlen(text) && h >= 0 && h < 24 && m >= 0 && m < 60 && s >= 0 && s < 60;
}

static gboolean is_12h_clock(const char *text)
{
    if (g_str_has_prefix(text, "\xe2\x80\x87"))
        text += 3;
    int h = -1, m = -1, s = -1, n = 0;
    char suffix[3] = { 0 };
    return sscanf(text, "%2d:%2d:%2d %2s%n", &h, &m, &s, suffix, &n) == 4 &&
           n == (int)strlen(text) && h >= 1 && h <= 12 && m >= 0 && m < 60 && s >= 0 && s < 60 &&
           (g_str_equal(suffix, "AM") || g_str_equal(suffix, "PM"));
}

static int clock_hour(const char *text)
{
    int h = -1, m = -1, s = -1;
    g_assert_cmpint(sscanf(text, "%2d:%2d:%2d", &h, &m, &s), ==, 3);
    return h;
}

static gboolean wait_label_change(GtkWidget *label, const char *before, gint64 timeout_us)
{
    gint64 end = g_get_monotonic_time() + timeout_us;
    while (g_get_monotonic_time() < end) {
        drain();
        if (g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), before) != 0)
            return TRUE;
        g_usleep(1000);
    }
    drain();
    return g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), before) != 0;
}

static gboolean wait_clock_format(GtkWidget *label, gboolean h24, gint64 timeout_us)
{
    gint64 end = g_get_monotonic_time() + timeout_us;
    for (;;) {
        drain();
        const char *text = gtk_label_get_text(GTK_LABEL(label));
        if (h24 ? is_24h_clock(text) : is_12h_clock(text))
            return TRUE;
        if (g_get_monotonic_time() >= end)
            return FALSE;
        g_usleep(1000);
    }
}

static guint model_items(GtkWidget *view)
{
    return g_list_model_get_n_items(G_LIST_MODEL(gtk_list_view_get_model(GTK_LIST_VIEW(view))));
}

static gboolean wait_items(GtkWidget *view, guint minimum)
{
    gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (model_items(view) < minimum && g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    return model_items(view) >= minimum;
}

static void test_time_zone(void)
{
    if (!g_file_test("/usr/share/zoneinfo/tzdata.zi", G_FILE_TEST_EXISTS) &&
        !g_file_test("/usr/share/zoneinfo/zone1970.tab", G_FILE_TEST_EXISTS)) {
        g_test_skip("no time zone list installed");
        return;
    }
    GtkWidget *window = adw_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 500);
    GtkWidget *page = page_time_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    run_for(50 * G_TIME_SPAN_MILLISECOND);

    GtkWidget *row = find_title(page, "Time zone");
    g_assert_nonnull(row);
    gint64 start = g_get_monotonic_time();
    g_signal_emit_by_name(row, "activated");
    gint64 elapsed_us = g_get_monotonic_time() - start;
    g_assert_cmpfloat(elapsed_us / 1000.0, <, 100.0);

    GtkWidget *view = find_widget(window, GTK_TYPE_LIST_VIEW);
    g_assert_nonnull(view);
    g_assert_cmpuint(model_items(view), ==, 0); /* the worker cannot have answered before a main loop turn */
    g_assert_true(wait_items(view, 100));
    guint total = model_items(view);
    g_assert_cmpuint(total, >, 100);

    GtkWidget *search = find_widget(window, GTK_TYPE_SEARCH_ENTRY);
    g_assert_nonnull(search);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search), 0);
    gtk_editable_set_text(GTK_EDITABLE(search), "berlin");
    run_for(50 * G_TIME_SPAN_MILLISECOND);
    guint found = model_items(view);
    g_assert_cmpuint(found, >, 0);
    g_assert_cmpuint(found, <, total);
    g_assert_nonnull(adw_window_get_visible_dialog(ADW_WINDOW(window)));

    guint position = 0;
    g_signal_emit_by_name(view, "activate", position);
    g_autofree char *chosen = NULL;
    g_assert_cmpuint(wait_timezone_set(&chosen), ==, 1);
    g_assert_cmpstr(chosen, ==, "Europe/Berlin");
    g_assert_true(wait_dialog_closed(ADW_WINDOW(window), 2 * G_TIME_SPAN_SECOND));
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(20 * G_TIME_SPAN_MILLISECOND);
}

static void test_keyboard(void)
{
    if (!g_file_test("/usr/share/X11/xkb/rules/evdev.lst", G_FILE_TEST_EXISTS)) {
        g_test_skip("no XKB rules installed");
        return;
    }
    GtkWidget *window = adw_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 500);
    GtkWidget *page = page_input_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    run_for(50 * G_TIME_SPAN_MILLISECOND);

    /* The system layout is named without loading the whole XKB list. */
    g_assert_nonnull(find_title(page, "English (US)"));
    GtkWidget *add = find_tooltip(page, "Add a layout");
    g_assert_nonnull(add);
    gint64 start = g_get_monotonic_time();
    g_signal_emit_by_name(add, "clicked");
    gint64 elapsed_us = g_get_monotonic_time() - start;
    g_assert_cmpfloat(elapsed_us / 1000.0, <, 100.0);

    GtkWidget *view = find_widget(window, GTK_TYPE_LIST_VIEW);
    g_assert_nonnull(view);
    g_assert_cmpuint(model_items(view), ==, 0);
    g_assert_true(wait_items(view, 100));
    guint total = model_items(view);
    g_assert_cmpuint(total, >, 100);

    GtkWidget *search = find_widget(window, GTK_TYPE_SEARCH_ENTRY);
    g_assert_nonnull(search);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search), 0);
    gtk_editable_set_text(GTK_EDITABLE(search), "german");
    run_for(50 * G_TIME_SPAN_MILLISECOND);
    guint found = model_items(view);
    g_assert_cmpuint(found, >, 0);
    g_assert_cmpuint(found, <, total);

    g_signal_emit_by_name(view, "activate", 0);
    run_for(50 * G_TIME_SPAN_MILLISECOND);
    g_auto(GStrv) layouts = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    g_assert_nonnull(layouts[0]);
    g_assert_cmpstr(layouts[0], ==, "de");
    g_assert_null(layouts[1]);
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(20 * G_TIME_SPAN_MILLISECOND);
}

static void test_keyboard_variant_title(void)
{
    if (!g_file_test("/usr/share/X11/xkb/rules/evdev.lst", G_FILE_TEST_EXISTS)) {
        g_test_skip("no XKB rules installed");
        return;
    }
    const char *want[] = { "us(intl)", NULL }, *none[] = { NULL };
    g_settings_set_strv(andesite_settings(), "keyboard-layouts", want);
    GtkWidget *window = adw_window_new();
    GtkWidget *page = page_input_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    g_assert_nonnull(find_title(page, "English (US, intl., with dead keys)"));
    gtk_window_destroy(GTK_WINDOW(window));
    g_settings_set_strv(andesite_settings(), "keyboard-layouts", none);
}

static void test_clock_refresh(void)
{
    GSettings *settings = andesite_settings();
    set_timezone("UTC");
    run_for(20 * G_TIME_SPAN_MILLISECOND);
    g_settings_set_boolean(settings, "clock-24h", TRUE);

    GtkWidget *window = adw_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 500);
    GtkWidget *page = page_time_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    GtkWidget *clock = find_class(page, "andesite-hero");
    g_assert_nonnull(clock);
    g_assert_true(wait_mapped(clock, TRUE));
    drain();
    g_assert_true(is_24h_clock(gtk_label_get_text(GTK_LABEL(clock))));

    /* The clock format change must be reflected without the 1s timer. */
    g_settings_set_boolean(settings, "clock-24h", FALSE);
    g_assert_true(wait_clock_format(clock, FALSE, 400 * 1000));
    g_settings_set_boolean(settings, "clock-24h", TRUE);
    g_assert_true(wait_clock_format(clock, TRUE, 400 * 1000));

    g_autofree char *utc_text = g_strdup(gtk_label_get_text(GTK_LABEL(clock)));
    g_autoptr(GDateTime) before = g_date_time_new_now_utc();
    set_timezone("Pacific/Kiritimati");
    g_assert_true(wait_label_change(clock, utc_text, 400 * 1000));
    g_assert_true(is_24h_clock(gtk_label_get_text(GTK_LABEL(clock))));
    g_autoptr(GDateTime) after = g_date_time_new_now_utc();
    int expected_before = (g_date_time_get_hour(before) + 14) % 24;
    int expected_after = (g_date_time_get_hour(after) + 14) % 24;
    int shown = clock_hour(gtk_label_get_text(GTK_LABEL(clock)));
    g_assert_true(shown == expected_before || shown == expected_after);

    /* While unmapped, neither watches nor a leaked timer may touch the label. */
    g_autofree char *mapped_text = g_strdup(gtk_label_get_text(GTK_LABEL(clock)));
    gtk_widget_set_visible(page, FALSE);
    g_assert_true(wait_mapped(clock, FALSE));
    g_settings_set_boolean(settings, "clock-24h", FALSE);
    set_timezone("UTC");
    run_for(1100 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(clock)), ==, mapped_text);

    gtk_widget_set_visible(page, TRUE);
    g_assert_true(wait_mapped(clock, TRUE));
    drain();
    g_assert_true(is_12h_clock(gtk_label_get_text(GTK_LABEL(clock))));
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(clock)), !=, mapped_text);

    g_settings_set_boolean(settings, "clock-24h", TRUE);
    drain();
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(20 * G_TIME_SPAN_MILLISECOND);
}

int main(int argc, char **argv)
{
    const char *session = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    if (session)
        g_setenv("DBUS_SYSTEM_BUS_ADDRESS", session, TRUE);
    g_test_init(&argc, &argv, NULL);
    adw_init();
    setup_service();
    g_test_add_func("/long-lists/time-clock-refresh", test_clock_refresh);
    g_test_add_func("/long-lists/time-zone", test_time_zone);
    g_test_add_func("/long-lists/keyboard", test_keyboard);
    g_test_add_func("/long-lists/keyboard-variant-title", test_keyboard_variant_title);
    return g_test_run();
}
