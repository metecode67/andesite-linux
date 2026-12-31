/* The short message above the taskbar after a volume, brightness or layout key. */
#include "shell.h"

static GtkWindow *window;
static GtkWidget *icon, *bar, *label;
static guint hide_id, say_id;
static char *say_text;

static gboolean say(gpointer data)
{
    say_id = 0;
    andesite_say(window, say_text);
    g_clear_pointer(&say_text, g_free);
    return G_SOURCE_REMOVE;
}

static gboolean hide(gpointer data)
{
    hide_id = 0;
    g_clear_handle_id(&say_id, g_source_remove);
    g_clear_pointer(&say_text, g_free);
    gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
    return G_SOURCE_REMOVE;
}

/* Wait until a run of repeated keys stops, so a screen reader hears only the final value. */
static void queue_say(const char *text)
{
    g_clear_handle_id(&say_id, g_source_remove);
    g_clear_pointer(&say_text, g_free);
    if (!text)
        return;
    say_text = g_strdup(text);
    say_id = g_timeout_add(300, say, NULL);
}

static void build(void)
{
    window = layer_window_new("osd", "Message", GTK_LAYER_SHELL_LAYER_OVERLAY, NULL);
    gtk_layer_set_anchor(window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_margin(window, GTK_LAYER_SHELL_EDGE_BOTTOM, 40);
    gtk_layer_set_keyboard_mode(window, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_add_css_class(box, "shell-card");
    gtk_widget_add_css_class(box, "open");
    gtk_widget_add_css_class(box, "osd-box");
    icon = gtk_image_new();
    bar = gtk_progress_bar_new();
    gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(bar, 180, -1);
    label = gtk_label_new(NULL);
    gtk_widget_add_css_class(label, "numeric");
    gtk_box_append(GTK_BOX(box), icon);
    gtk_box_append(GTK_BOX(box), bar);
    gtk_box_append(GTK_BOX(box), label);
    gtk_window_set_child(window, box);
}

void osd_show(const char *kind, double value, const char *text)
{
    static const struct { const char *kind, *icon; } icons[] = {
        { "microphone", "audio-input-microphone-symbolic" }, { "brightness", "display-brightness-symbolic" },
        { "keyboard", "input-keyboard-symbolic" }, { "message", "dialog-information-symbolic" } };
    const char *name = "dialog-information-symbolic";
    gboolean level = g_str_equal(kind, "volume") || g_str_equal(kind, "brightness") || g_str_equal(kind, "microphone");
    if (!window)
        build();
    for (gsize i = 0; i < G_N_ELEMENTS(icons); i++)
        if (g_str_equal(kind, icons[i].kind))
            name = icons[i].icon;
    if (g_str_equal(kind, "volume") || g_str_equal(kind, "mute"))
        name = andesite_volume_icon(value, g_str_equal(kind, "mute"));
    if (!text && g_str_equal(kind, "mute"))
        text = "Muted";
    value = CLAMP(value, 0, 1);
    g_autofree char *percent = g_strdup_printf("%.0f%%", value * 100);
    gtk_image_set_from_icon_name(GTK_IMAGE(icon), name);
    gtk_widget_set_visible(bar, level);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), value);
    gtk_label_set_text(GTK_LABEL(label), text ? text : level ? percent : "");
    gtk_label_set_width_chars(GTK_LABEL(label), level && !text ? 5 : -1);
    gtk_window_set_default_size(window, 1, 1);
    gtk_window_present(window);
    g_autofree char *spoken = text ? g_strdup(text) : level ? g_strdup_printf("%c%s %s", g_ascii_toupper(*kind), kind + 1, percent) : NULL;
    queue_say(spoken);
    g_clear_handle_id(&hide_id, g_source_remove);
    hide_id = g_timeout_add(1500, hide, NULL);
}
