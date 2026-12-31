/* The permission prompt. Only this process ever sees the password; it goes to andesited,
 * which then lets the asking program through for a few minutes. */
#include "shell.h"

typedef struct { char *bus_name, *program, *reason; GIcon *icon; AuthFunc done; gpointer data; gboolean in_flight; } Request;

static GQueue queue = G_QUEUE_INIT;
static Request *current;
static GtkWindow *window;
static GtkWidget *entry, *error_label, *allow, *deny, *who, *spinner;
static GPtrArray *admins; /* names */

static void next(void);

static void request_free(Request *r)
{
    g_free(r->bus_name);
    g_free(r->program);
    g_free(r->reason);
    g_clear_object(&r->icon);
    g_free(r);
}

static void finish(gboolean granted)
{
    Request *r = g_steal_pointer(&current);
    if (!r)
        return;
    if (window) {
        gtk_editable_set_text(GTK_EDITABLE(entry), "");
        gtk_window_destroy(window);
        window = NULL;
    }
    /* The completion callback owns the in-flight Request, even if done reenters the loop. */
    gboolean in_flight = r->in_flight;
    r->done(granted, r->data);
    if (!in_flight)
        request_free(r);
    next();
}

static void show_error(const char *text)
{
    gtk_label_set_text(GTK_LABEL(error_label), text);
    gtk_widget_set_visible(error_label, TRUE);
    gtk_widget_add_css_class(entry, "error");
    gtk_editable_set_text(GTK_EDITABLE(entry), "");
    gtk_widget_grab_focus(entry);
    andesite_say(entry, text);
}

static void on_unlocked(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *r = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    r->in_flight = FALSE;
    if (r != current) {
        request_free(r); /* cancelled meanwhile; never confuse it with a later Request */
        return;
    }
    if (reply) {
        finish(TRUE);
        return;
    }
    gtk_widget_set_sensitive(entry, TRUE);
    gtk_widget_set_sensitive(allow, TRUE);
    gtk_widget_set_sensitive(deny, TRUE);
    gtk_spinner_stop(GTK_SPINNER(spinner));
    g_autofree char *name = g_dbus_error_get_remote_error(error), *text = andesite_error_text(error);
    if (g_strcmp0(name, "org.andesite.Error.AuthFailed") == 0)
        show_error("That password is not right.");
    else
        show_error(text ? text : "This did not work.");
}

static void on_allow(GtkWidget *w, gpointer data)
{
    if (!current || current->in_flight || (w != allow && w != entry))
        return;
    current->in_flight = TRUE;
    const char *admin = "";
    if (admins && admins->len > 1 && who)
        admin = admins->pdata[gtk_drop_down_get_selected(GTK_DROP_DOWN(who))];
    else if (admins && admins->len == 1)
        admin = admins->pdata[0];
    gtk_widget_set_sensitive(entry, FALSE);
    gtk_widget_set_sensitive(allow, FALSE);
    gtk_widget_set_sensitive(deny, FALSE);
    gtk_spinner_start(GTK_SPINNER(spinner));
    andesite_call("Auth", "UnlockFor",
                  g_variant_new("(sss)", current->bus_name, admin, gtk_editable_get_text(GTK_EDITABLE(entry))),
                  NULL, NULL, on_unlocked, current);
}

static void on_deny(GtkWidget *w, gpointer data)
{
    if (current && current->in_flight)
        return; /* the password has already been sent; wait for the answer */
    finish(FALSE);
}

static gboolean on_key(GtkEventControllerKey *c, guint key, guint code, GdkModifierType mods, gpointer data)
{
    if (key != GDK_KEY_Escape)
        return FALSE;
    if (!current || current->in_flight)
        return TRUE;
    finish(FALSE);
    return TRUE;
}

static void build(void)
{
    window = layer_window_new("auth", current->reason, GTK_LAYER_SHELL_LAYER_OVERLAY, NULL);
    gtk_widget_add_css_class(GTK_WIDGET(window), "shade-behind");
    for (int e = 0; e < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; e++)
        gtk_layer_set_anchor(window, e, TRUE);
    gtk_layer_set_exclusive_zone(window, -1);
    gtk_layer_set_keyboard_mode(window, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_add_css_class(card, "shell-card");
    gtk_widget_add_css_class(card, "open");
    gtk_widget_add_css_class(box, "dialog-box");
    gtk_widget_set_size_request(box, 400, -1);
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(card), box);

    GtkWidget *image = gtk_image_new();
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    if (current->icon && gtk_icon_theme_has_gicon(theme, current->icon)) gtk_image_set_from_gicon(GTK_IMAGE(image), current->icon);
    else gtk_image_set_from_icon_name(GTK_IMAGE(image), "system-lock-screen-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(image), 48);
    GtkWidget *title = gtk_label_new(current->reason);
    gtk_widget_add_css_class(title, "title-3");
    gtk_label_set_wrap(GTK_LABEL(title), TRUE);
    gtk_label_set_justify(GTK_LABEL(title), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars(GTK_LABEL(title), 36);
    g_autofree char *text = admins && admins->len == 1 && !g_str_equal(admins->pdata[0], g_get_user_name())
        ? g_strdup_printf("%s asks for permission. Enter the password of the administrator %s.", current->program, (char *)admins->pdata[0])
        : g_strdup_printf("%s asks for permission. Enter %s password to allow it.", current->program, admins && admins->len > 1 ? "an administrator's" : "your");
    GtkWidget *info = gtk_label_new(text);
    gtk_label_set_wrap(GTK_LABEL(info), TRUE);
    gtk_label_set_justify(GTK_LABEL(info), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars(GTK_LABEL(info), 42);
    gtk_box_append(GTK_BOX(box), image);
    gtk_box_append(GTK_BOX(box), title);
    gtk_box_append(GTK_BOX(box), info);

    who = NULL;
    if (admins && admins->len > 1) {
        g_autoptr(GtkStringList) names = gtk_string_list_new(NULL);
        guint me = 0;
        for (guint i = 0; i < admins->len; i++) {
            gtk_string_list_append(names, admins->pdata[i]);
            if (g_str_equal(admins->pdata[i], g_get_user_name()))
                me = i;
        }
        who = gtk_drop_down_new(G_LIST_MODEL(g_steal_pointer(&names)), NULL);
        gtk_drop_down_set_selected(GTK_DROP_DOWN(who), me);
        andesite_label(who, "Administrator");
        gtk_box_append(GTK_BOX(box), who);
    }
    entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(entry), TRUE);
    g_object_set(entry, "placeholder-text", "Password", NULL);
    andesite_label(entry, "Password");
    andesite_describe(entry, text); /* the focus starts here, below what it is about */
    g_signal_connect(entry, "activate", G_CALLBACK(on_allow), NULL);
    gtk_box_append(GTK_BOX(box), entry);
    error_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(error_label, "error");
    gtk_label_set_wrap(GTK_LABEL(error_label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(error_label), 42);
    gtk_widget_set_visible(error_label, FALSE);
    gtk_box_append(GTK_BOX(box), error_label);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    deny = gtk_button_new_with_label("Deny");
    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    spinner = gtk_spinner_new();
    allow = gtk_button_new();
    gtk_widget_set_halign(line, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(line), spinner);
    gtk_box_append(GTK_BOX(line), gtk_label_new("Allow"));
    gtk_button_set_child(GTK_BUTTON(allow), line);
    gtk_widget_add_css_class(allow, "suggested-action");
    gtk_box_set_homogeneous(GTK_BOX(buttons), TRUE);
    gtk_widget_set_margin_top(buttons, 6);
    gtk_box_append(GTK_BOX(buttons), deny);
    gtk_box_append(GTK_BOX(buttons), allow);
    gtk_box_append(GTK_BOX(box), buttons);
    g_signal_connect(deny, "clicked", G_CALLBACK(on_deny), NULL);
    g_signal_connect(allow, "clicked", G_CALLBACK(on_allow), NULL);
    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key), NULL);
    gtk_widget_add_controller(GTK_WIDGET(window), key);
    gtk_window_set_child(window, card);
    gtk_window_present(window);
    gtk_widget_grab_focus(entry);
}

static void on_users(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    if (!current || window)
        return;
    g_clear_pointer(&admins, g_ptr_array_unref);
    admins = g_ptr_array_new_with_free_func(g_free);
    g_autoptr(GVariant) list = reply ? g_variant_get_child_value(reply, 0) : NULL;
    for (gsize i = 0; list && i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) u = g_variant_get_child_value(list, i);
        if (andesite_dict_bool(u, "admin"))
            g_ptr_array_add(admins, g_strdup(andesite_dict_string(u, "name")));
    }
    /* Somebody who is an administrator answers for himself. */
    for (guint i = 0; i < admins->len; i++)
        if (g_str_equal(admins->pdata[i], g_get_user_name())) {
            g_ptr_array_set_size(admins, 0);
            g_ptr_array_add(admins, g_strdup(g_get_user_name()));
        }
    build();
}

static void next(void)
{
    if (current || !(current = g_queue_pop_head(&queue)))
        return;
    panels_close_all();
    andesite_call("Users", "ListUsers", NULL, NULL, NULL, on_users, NULL);
}

void auth_ask(const char *bus_name, const char *program, GIcon *icon, const char *reason, AuthFunc done, gpointer data)
{
    if (lock_is_locked() || g_queue_get_length(&queue) >= 5) {
        done(FALSE, data);
        return;
    }
    Request *r = g_new0(Request, 1);
    *r = (Request){ g_strdup(bus_name), g_strdup(program ? program : "A program"), g_strdup(reason), icon ? g_object_ref(icon) : NULL, done, data };
    g_queue_push_tail(&queue, r);
    next();
}
