/* The power menu and logging out. */
#include "shell.h"

static Panel *menu, *confirm;
static GtkWidget *suspend, *first, *question, *apps_label, *yes;
static PowerAction asked;

static void on_failed(GObject *source, GAsyncResult *result, gpointer title)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = reply ? NULL : andesite_error_text(error);
    if (text)
        notify_send("power", "dialog-error-symbolic", title, text, NULL, TRUE, NULL, NULL, NULL);
}

/* andesite-session ends when the compositor does. */
static void end_session(void)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) p = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, &error, "labwc", "--exit", NULL);
    if (!p)
        notify_send("power", "dialog-error-symbolic", "Cannot log out", error->message, NULL, TRUE, NULL, NULL, NULL);
}

void power_suspend(void) { andesite_call("Power", "Suspend", NULL, NULL, NULL, on_failed, "Cannot suspend"); }

static void power_do(PowerAction action)
{
    if (action == POWER_LOG_OUT) end_session();
    else if (action == POWER_RESTART) andesite_call("Power", "Reboot", NULL, NULL, NULL, on_failed, "Cannot restart");
    else andesite_call("Power", "PowerOff", NULL, NULL, NULL, on_failed, "Cannot power off");
}

static void on_confirm(GtkButton *b, gpointer data)
{
    panel_close(confirm);
    power_do(asked);
}

static void on_cancel(GtkButton *b, gpointer data) { panel_close(confirm); }

void power_ask(PowerAction action)
{
    static const struct { const char *question, *button; } texts[] = {
        { "Log out now?", "Log out" }, { "Restart now?", "Restart" }, { "Power off now?", "Power off" } };
    guint n = g_list_model_get_n_items(windows_list());
    if (!n) {
        panels_close_all();
        power_do(action);
        return;
    }
    asked = action;
    if (!confirm) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12), *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget *no = gtk_button_new_with_label("Cancel");
        yes = gtk_button_new();
        gtk_widget_add_css_class(box, "dialog-box");
        gtk_widget_set_size_request(box, 380, -1);
        question = gtk_label_new(NULL);
        gtk_widget_add_css_class(question, "title-3");
        apps_label = gtk_label_new(NULL);
        gtk_label_set_wrap(GTK_LABEL(apps_label), TRUE);
        gtk_label_set_justify(GTK_LABEL(apps_label), GTK_JUSTIFY_CENTER);
        gtk_label_set_max_width_chars(GTK_LABEL(apps_label), 44);
        gtk_widget_add_css_class(yes, "destructive-action");
        gtk_box_set_homogeneous(GTK_BOX(buttons), TRUE);
        gtk_widget_set_margin_top(buttons, 8);
        gtk_box_append(GTK_BOX(buttons), no);
        gtk_box_append(GTK_BOX(buttons), yes);
        gtk_box_append(GTK_BOX(box), question);
        gtk_box_append(GTK_BOX(box), apps_label);
        gtk_box_append(GTK_BOX(box), buttons);
        g_signal_connect(no, "clicked", G_CALLBACK(on_cancel), NULL);
        g_signal_connect(yes, "clicked", G_CALLBACK(on_confirm), NULL);
        confirm = panel_new("confirm", "End the session", box, GTK_ALIGN_CENTER, GTK_ALIGN_CENTER, NULL, NULL);
    }
    g_autofree char *text = n == 1 ? g_strdup("One window is open. Work that is not saved will be lost.")
        : g_strdup_printf("%u windows are open. Work that is not saved will be lost.", n);
    gtk_label_set_text(GTK_LABEL(question), texts[action].question);
    gtk_button_set_label(GTK_BUTTON(yes), texts[action].button);
    gtk_label_set_text(GTK_LABEL(apps_label), text);
    panel_open(confirm, NULL);
}

static void on_choice(GtkButton *b, gpointer data)
{
    switch (GPOINTER_TO_INT(data)) {
    case 0:
        panel_close(menu);
        lock_screen();
        break;
    case 1:
        panel_close(menu);
        power_suspend();
        break;
    case 2:
        power_ask(POWER_LOG_OUT);
        break;
    case 3:
        power_ask(POWER_RESTART);
        break;
    default:
        power_ask(POWER_OFF);
    }
}

static void update_suspend(gpointer data)
{
    gtk_widget_set_visible(suspend, andesite_get_bool("Power", "CanSuspend", FALSE));
}

static void on_opened(gpointer p)
{
    gtk_widget_add_css_class(GTK_WIDGET(panel_window(menu)), "shade-behind");
    gtk_widget_grab_focus(first);
}

void power_menu(void)
{
    static const struct { const char *icon, *label; } items[] = {
        { "system-lock-screen-symbolic", "Lock" }, { "weather-clear-night-symbolic", "Sleep" }, { "system-log-out-symbolic", "Log out" },
        { "system-reboot-symbolic", "Restart" }, { "system-shutdown-symbolic", "Power off" } };
    if (!menu) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_add_css_class(row, "power-row");
        for (gsize i = 0; i < G_N_ELEMENTS(items); i++) {
            GtkWidget *b = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *icon = gtk_image_new_from_icon_name(items[i].icon);
            gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
            gtk_box_append(GTK_BOX(box), icon);
            gtk_box_append(GTK_BOX(box), gtk_label_new(items[i].label));
            gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
            gtk_button_set_child(GTK_BUTTON(b), box);
            gtk_widget_add_css_class(b, "power-button");
            gtk_widget_add_css_class(b, "flat");
            g_signal_connect(b, "clicked", G_CALLBACK(on_choice), GINT_TO_POINTER((int)i));
            gtk_box_append(GTK_BOX(row), b);
            if (i == 0) first = b;
            if (i == 1) suspend = b;
        }
        menu = panel_new("power", "Power", row, GTK_ALIGN_CENTER, GTK_ALIGN_CENTER, on_opened, NULL);
        andesite_watch("Power", suspend, update_suspend, NULL);
    }
    panel_toggle(menu, NULL);
}
