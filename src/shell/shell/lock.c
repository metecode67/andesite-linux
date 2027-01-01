/* The lock screen, on the compositor's session lock: while it holds, nothing else is shown,
 * also when this process dies. The password check is andesited's. */
#include "shell.h"
#include <gtk4-session-lock.h>
#include <glib/gstdio.h>

static GtkSessionLockInstance *lock;
static GSList *faces;            /* one for each monitor */
static gboolean wanted, checking;
static guint clock_id;

typedef struct { GtkWidget *time, *date, *entry, *message, *spinner, *summary, *status, *sleep; } Face;

gboolean lock_is_locked(void) { return wanted; }

/* Survives a crash of the shell, not the session. */
static char *marker(void) { return g_build_filename(g_get_user_runtime_dir(), "andesite-locked", NULL); }

static void unlock(void)
{
    g_autofree char *path = marker();
    g_unlink(path);
    wanted = FALSE;
    g_clear_handle_id(&clock_id, g_source_remove);
    gtk_session_lock_instance_unlock(lock);
    gdk_display_sync(gdk_display_get_default());
    shell_set_locked(FALSE);
}

static void set_busy(gboolean busy)
{
    checking = busy;
    for (GSList *l = faces; l; l = l->next) {
        Face *f = l->data;
        gtk_widget_set_sensitive(f->entry, !busy);
        gtk_spinner_set_spinning(GTK_SPINNER(f->spinner), busy);
        if (!busy)
            gtk_widget_grab_focus(f->entry);
    }
}

static void say(const char *text)
{
    for (GSList *l = faces; l; l = l->next)
        gtk_label_set_text(GTK_LABEL(((Face *)l->data)->message), text);
    if (faces) /* one screen is enough */
        andesite_say(((Face *)faces->data)->entry, text);
}

static void on_checked(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    gboolean ok = FALSE;
    if (reply)
        g_variant_get(reply, "(b)", &ok);
    if (ok) {
        unlock();
        return;
    }
    set_busy(FALSE);
    g_autofree char *text = reply ? g_strdup("That password is not right.")
        : andesite_system_available() ? andesite_error_text(error)
        : g_strdup("The system service is not running. Press Ctrl+Alt+F2 for a console.");
    say(text ? text : "This did not work.");
}

static void on_enter(GtkWidget *entry, gpointer data)
{
    if (checking)
        return;
    g_autofree char *password = g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry)));
    say("");
    set_busy(TRUE);
    andesite_call("Auth", "CheckPassword", g_variant_new("(s)", password), NULL, NULL, on_checked, NULL);
    gtk_editable_set_text(GTK_EDITABLE(entry), "");
    memset(password, 0, strlen(password));
}

static gboolean tick(gpointer data)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *time = g_date_time_format(now, g_settings_get_boolean(andesite_settings(), "clock-24h") ? "%H:%M" : "%-I:%M");
    g_autofree char *date = g_date_time_format(now, "%A, %-d %B");
    for (GSList *l = faces; l; l = l->next) {
        gtk_label_set_text(GTK_LABEL(((Face *)l->data)->time), time);
        gtk_label_set_text(GTK_LABEL(((Face *)l->data)->date), date);
    }
    clock_id = g_timeout_add_seconds(60 - g_date_time_get_second(now), tick, NULL);
    return G_SOURCE_REMOVE;
}

/* The timer stood still while the computer slept, and this screen is the first to be seen afterwards. */
static void on_resumed(GVariant *params, gpointer data)
{
    if (!clock_id)
        return;
    g_clear_handle_id(&clock_id, g_source_remove);
    tick(NULL);
}

static void update_summary(gpointer data)
{
    Face *f = data;
    g_autoptr(GPtrArray) lines = notify_lock_summary();
    g_ptr_array_add(lines, NULL);
    g_autofree char *text = g_strjoinv("\n", (char **)lines->pdata);
    gtk_label_set_text(GTK_LABEL(f->summary), text);
    gtk_widget_set_visible(f->summary, *text != 0);
}

static void update_battery(gpointer data)
{
    Face *f = data;
    gboolean present = andesite_get_bool("Power", "BatteryPresent", FALSE);
    g_autofree char *text = g_strdup_printf("%.0f%%", andesite_get_double("Power", "BatteryPercent", 0));
    gtk_label_set_text(GTK_LABEL(f->status), present ? text : "");
    gtk_widget_set_visible(f->sleep, andesite_get_bool("Power", "CanSuspend", FALSE));
}

static void on_face_gone(gpointer data, GObject *window)
{
    faces = g_slist_remove(faces, data);
    g_free(data);
}

static void on_sleep(GtkButton *b, gpointer data) { andesite_call("Power", "Suspend", NULL, NULL, NULL, NULL, NULL); }
static void on_off(GtkButton *b, gpointer data) { andesite_call("Power", "PowerOff", NULL, NULL, NULL, NULL, NULL); }

static void on_users(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(AdwAvatar) avatar = data;
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    if (!gtk_widget_get_root(GTK_WIDGET(avatar)))
        return; /* the screen was unlocked before the list arrived */
    g_autoptr(GVariant) list = reply ? g_variant_get_child_value(reply, 0) : NULL;
    for (gsize i = 0; list && i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) u = g_variant_get_child_value(list, i);
        if (!g_str_equal(andesite_dict_string(u, "name"), g_get_user_name()))
            continue;
        const char *full = andesite_dict_string(u, "full_name"), *icon = andesite_dict_string(u, "icon");
        g_autoptr(GdkTexture) picture = *icon ? gdk_texture_new_from_filename(icon, NULL) : NULL;
        adw_avatar_set_custom_image(avatar, GDK_PAINTABLE(picture));
        GtkWidget *name = g_object_get_data(G_OBJECT(avatar), "name");
        if (*full) {
            adw_avatar_set_text(avatar, full);
            gtk_label_set_text(GTK_LABEL(name), full);
        }
    }
}

static void on_monitor(GtkSessionLockInstance *instance, GdkMonitor *monitor, gpointer data)
{
    Face *f = g_new0(Face, 1);
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_application(window, shell_app());
    gtk_window_set_title(window, "Locked");
    gtk_widget_add_css_class(GTK_WIDGET(window), "lock");
    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *picture = gtk_picture_new();
    desktop_show_dimmed(GTK_PICTURE(picture));
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
    GtkWidget *shade = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(shade, "lock-shade");
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), shade);

    GtkWidget *column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_halign(column, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(column, GTK_ALIGN_CENTER);
    f->time = gtk_label_new(NULL);
    f->date = gtk_label_new(NULL);
    gtk_widget_add_css_class(f->time, "lock-time");
    gtk_widget_add_css_class(f->date, "lock-date");
    gtk_box_append(GTK_BOX(column), f->time);
    gtk_box_append(GTK_BOX(column), f->date);
    GtkWidget *avatar = adw_avatar_new(80, g_get_user_name(), TRUE), *name = gtk_label_new(g_get_user_name());
    gtk_widget_set_margin_top(avatar, 48);
    gtk_widget_add_css_class(name, "title-3");
    g_object_set_data_full(G_OBJECT(avatar), "name", g_object_ref(name), g_object_unref);
    gtk_box_append(GTK_BOX(column), avatar);
    gtk_box_append(GTK_BOX(column), name);
    f->entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(f->entry), TRUE);
    g_object_set(f->entry, "placeholder-text", "Password", NULL);
    andesite_label(f->entry, "Password");
    gtk_widget_set_size_request(f->entry, 280, -1);
    gtk_widget_set_halign(f->entry, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(f->entry, "lock-entry");
    g_signal_connect(f->entry, "activate", G_CALLBACK(on_enter), NULL);
    gtk_box_append(GTK_BOX(column), f->entry);
    f->message = gtk_label_new(NULL);
    gtk_box_append(GTK_BOX(column), f->message);
    f->spinner = gtk_spinner_new();
    gtk_box_append(GTK_BOX(column), f->spinner);
    f->summary = gtk_label_new(NULL);
    gtk_label_set_justify(GTK_LABEL(f->summary), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(f->summary, "lock-summary");
    gtk_box_append(GTK_BOX(column), f->summary);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), column);

    GtkWidget *corner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    f->status = gtk_label_new(NULL);
    GtkWidget *sleep = gtk_button_new_from_icon_name("weather-clear-night-symbolic"), *off = gtk_button_new_from_icon_name("system-shutdown-symbolic");
    gtk_widget_set_tooltip_text(sleep, "Sleep");
    gtk_widget_set_tooltip_text(off, "Power off");
    f->sleep = sleep;
    gtk_widget_add_css_class(sleep, "circular");
    gtk_widget_add_css_class(off, "circular");
    g_signal_connect(sleep, "clicked", G_CALLBACK(on_sleep), NULL);
    g_signal_connect(off, "clicked", G_CALLBACK(on_off), NULL);
    gtk_box_append(GTK_BOX(corner), f->status);
    gtk_box_append(GTK_BOX(corner), sleep);
    gtk_box_append(GTK_BOX(corner), off);
    gtk_widget_set_halign(corner, GTK_ALIGN_END);
    gtk_widget_set_valign(corner, GTK_ALIGN_END);
    gtk_widget_set_margin_end(corner, 24);
    gtk_widget_set_margin_bottom(corner, 24);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), corner);
    gtk_window_set_child(window, overlay);

    faces = g_slist_prepend(faces, f);
    g_object_weak_ref(G_OBJECT(window), on_face_gone, f);
    notify_watch(window, update_summary, f);
    andesite_watch("Power", window, update_battery, f);
    andesite_call("Users", "ListUsers", NULL, NULL, NULL, on_users, g_object_ref(avatar));
    gtk_session_lock_instance_assign_window_to_monitor(instance, window, monitor);
    gtk_widget_grab_focus(f->entry);
    g_clear_handle_id(&clock_id, g_source_remove);
    tick(NULL);
}

static void on_locked(GtkSessionLockInstance *instance, gpointer data) { shell_set_locked(TRUE); }

static void on_failed(GtkSessionLockInstance *instance, gpointer data)
{
    wanted = FALSE;
    g_autofree char *path = marker();
    g_unlink(path);
    notify_send("lock", "dialog-error-symbolic", "The screen could not be locked", NULL, NULL, TRUE, NULL, NULL, NULL);
}

void lock_screen(void)
{
    if (wanted)
        return;
    if (!gtk_session_lock_is_supported()) {
        on_failed(NULL, NULL);
        return;
    }
    wanted = TRUE;
    checking = FALSE;
    panels_close_all();
    g_autofree char *path = marker();
    g_file_set_contents(path, "", 0, NULL);
    if (!lock) {
        lock = gtk_session_lock_instance_new();
        g_signal_connect(lock, "monitor", G_CALLBACK(on_monitor), NULL);
        g_signal_connect(lock, "locked", G_CALLBACK(on_locked), NULL);
        g_signal_connect(lock, "failed", G_CALLBACK(on_failed), NULL);
    }
    gtk_session_lock_instance_lock(lock);
}

void lock_init(void)
{
    g_autofree char *path = marker();
    andesite_on_signal("Power", "Resumed", shell_app(), on_resumed, NULL);
    if (g_file_test(path, G_FILE_TEST_EXISTS))
        lock_screen();
}
