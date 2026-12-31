#include "settings.h"

/* --- Keyboard layouts ----------------------------------------------------- */

typedef struct { char *id, *title; } Layout;
static void layout_free(gpointer p) { Layout *l = p; g_free(l->id); g_free(l->title); g_free(l); }

/* "us" or "us(intl)" with their names, from the XKB rules */
static GPtrArray *all_layouts(void)
{
    static GPtrArray *layouts;
    g_autofree char *text = NULL;
    if (layouts)
        return layouts;
    layouts = g_ptr_array_new_with_free_func(layout_free);
    if (!g_file_get_contents("/usr/share/X11/xkb/rules/evdev.lst", &text, NULL, NULL))
        return layouts;
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    char section = 0;
    for (int i = 0; lines[i]; i++) {
        char *line = g_strstrip(lines[i]);
        if (*line == '!') {
            section = g_str_has_prefix(line, "! layout") ? 'l' : g_str_has_prefix(line, "! variant") ? 'v' : 0;
            continue;
        }
        char *rest = strpbrk(line, " \t");
        if (!section || !rest)
            continue;
        *rest++ = 0;
        rest = g_strchug(rest);
        Layout *l = g_new0(Layout, 1);
        char *colon = strstr(rest, ": ");
        if (section == 'v' && colon) {  /* "intl   us: English (US, intl.)" */
            *colon = 0;
            l->id = g_strdup_printf("%s(%s)", rest, line);
            l->title = g_strdup(colon + 2);
        } else {
            l->id = g_strdup(line);
            l->title = g_strdup(rest);
        }
        g_ptr_array_add(layouts, l);
    }
    return layouts;
}

static const char *layout_title(const char *id)
{
    GPtrArray *all = all_layouts();
    for (guint i = 0; i < all->len; i++)
        if (g_str_equal(((Layout *)all->pdata[i])->id, id))
            return ((Layout *)all->pdata[i])->title;
    return id;
}

static void change_layouts(const char *add, const char *remove, const char *up)
{
    g_auto(GStrv) now = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    g_autoptr(GPtrArray) list = g_ptr_array_new();
    for (int i = 0; now[i]; i++) {
        if (g_strcmp0(now[i], remove) == 0 || g_strcmp0(now[i], add) == 0)
            continue;
        g_ptr_array_add(list, now[i]);
        if (g_strcmp0(now[i], up) == 0 && list->len > 1) {
            gpointer t = list->pdata[list->len - 2];
            list->pdata[list->len - 2] = list->pdata[list->len - 1];
            list->pdata[list->len - 1] = t;
        }
    }
    if (add && list->len < 4) /* XKB has four groups */
        g_ptr_array_add(list, (gpointer)add);
    g_ptr_array_add(list, NULL);
    g_settings_set_strv(andesite_settings(), "keyboard-layouts", (const char *const *)list->pdata);
}

static void on_remove(GtkButton *button, gpointer data) { change_layouts(NULL, g_object_get_data(G_OBJECT(button), "id"), NULL); }
static void on_up(GtkButton *button, gpointer data) { change_layouts(NULL, NULL, g_object_get_data(G_OBJECT(button), "id")); }

static void fill_layouts(GSettings *s, const char *key, gpointer group)
{
    g_auto(GStrv) now = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    group_clear(group);
    if (!now[0]) {
        g_autofree char *system = andesite_get_string("Locale", "KeyboardLayout", "us");
        GtkWidget *row = adw_action_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), layout_title(system));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "Same as the login screen");
        group_track(group, row);
    }
    for (int i = 0; now[i]; i++) {
        GtkWidget *row = adw_action_row_new(), *remove = flat_button("list-remove-symbolic", "Remove", TRUE);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), layout_title(now[i]));
        if (i) {
            GtkWidget *up = flat_button("go-up-symbolic", "Move up", TRUE);
            g_object_set_data_full(G_OBJECT(up), "id", g_strdup(now[i]), g_free);
            g_signal_connect(up, "clicked", G_CALLBACK(on_up), NULL);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), up);
        }
        g_object_set_data_full(G_OBJECT(remove), "id", g_strdup(now[i]), g_free);
        g_signal_connect(remove, "clicked", G_CALLBACK(on_remove), NULL);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), remove);
        group_track(group, row);
    }
}

static gboolean layout_filter(GtkListBoxRow *row, gpointer search)
{
    g_autofree char *want = g_utf8_casefold(gtk_editable_get_text(search), -1);
    return !*want || strstr(g_object_get_data(G_OBJECT(row), "fold"), want);
}

static void on_layout_row(GtkListBox *list, GtkListBoxRow *row, gpointer dialog)
{
    change_layouts(g_object_get_data(G_OBJECT(row), "id"), NULL, NULL);
    adw_dialog_close(dialog);
}

static void on_add(GtkButton *button, gpointer data)
{
    g_auto(GStrv) now = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    if (g_strv_length(now) >= 4) {
        andesite_toast(GTK_WIDGET(button), "Four layouts at most: remove one first");
        return;
    }
    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new(), *search = gtk_search_entry_new();
    GtkWidget *scroll = gtk_scrolled_window_new(), *list = gtk_list_box_new();
    GPtrArray *all = all_layouts();
    for (guint i = 0; i < all->len; i++) {
        Layout *l = all->pdata[i];
        GtkWidget *row = gtk_list_box_row_new(), *label = gtk_label_new(l->title);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_margin_top(label, 9);
        gtk_widget_set_margin_bottom(label, 9);
        gtk_widget_set_margin_start(label, 12);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
        andesite_label(row, l->title);
        g_autofree char *both = g_strconcat(l->title, " ", l->id, NULL);
        g_object_set_data(G_OBJECT(row), "id", l->id);
        g_object_set_data_full(G_OBJECT(row), "fold", g_utf8_casefold(both, -1), g_free);
        gtk_list_box_append(GTK_LIST_BOX(list), row);
    }
    gtk_list_box_set_filter_func(GTK_LIST_BOX(list), layout_filter, search, NULL);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    g_signal_connect_swapped(search, "search-changed", G_CALLBACK(gtk_list_box_invalidate_filter), list);
    g_signal_connect(list, "row-activated", G_CALLBACK(on_layout_row), dialog);
    gtk_widget_set_hexpand(search, TRUE);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), "Language or layout");
    andesite_label(search, "Search language or layout");
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), search);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroll);
    adw_dialog_set_child(dialog, view);
    adw_dialog_set_title(dialog, "Add a keyboard layout");
    adw_dialog_set_content_width(dialog, 440);
    adw_dialog_set_content_height(dialog, 540);
    adw_dialog_present(dialog, GTK_WIDGET(button));
    gtk_widget_grab_focus(search);
}

/* --- Shortcuts ------------------------------------------------------------ */

static void on_shortcuts(GtkWidget *row, gpointer data)
{
    static const char *const keys[][2] = {
        { "Super", "Start and search" }, { "Super+A", "Quick settings" }, { "Super+N", "Notifications and calendar" },
        { "Super+E", "Files" }, { "Super+I", "Settings" }, { "Super+B", "Web browser" }, { "Super+T, Super+Return", "Terminal" },
        { "Super+R", "Run a command" }, { "Super+D", "Show the desktop" }, { "Super+L", "Lock the screen" },
        { "Ctrl+Alt+Delete", "Power menu" }, { "Alt+Tab, Super+Tab", "Next window" }, { "Alt+F4, Super+Q", "Close the window" },
        { "Super+Up", "Maximize" }, { "Super+Down", "Minimize" }, { "Super+Left / Right", "Window to the left or right half" },
        { "Super+Shift+Left / Right", "Move the window to the next display" }, { "Super+Shift+Up / Down", "Window to the top or bottom half" },
        { "Super+F", "Full screen" }, { "Super+Ctrl+Left / Right", "Other workspace" },
        { "Super+Ctrl+Shift+Left / Right", "Take the window to another workspace" },
        { "Super+1 … 9", "Workspace" }, { "Super+Shift+1 … 9", "Move the window to a workspace" },
        { "Super+Space", "Next keyboard layout" }, { "Print", "Picture of the screen" }, { "Alt+Print", "Picture of the window" },
        { "Super+Shift+S", "Picture of an area" }, { "Super+Alt+S", "Screen reader on or off" }, { "Ctrl+Shift+Esc", "System Monitor" },
    };
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, NULL);
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) {
        GtkWidget *r = adw_action_row_new(), *label = gtk_label_new(keys[i][0]);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), keys[i][1]);
        gtk_widget_add_css_class(label, "dim-label");
        adw_action_row_add_suffix(ADW_ACTION_ROW(r), label);
        adw_preferences_group_add(group, r);
    }
    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(page));
    adw_dialog_set_child(dialog, view);
    adw_dialog_set_title(dialog, "Keyboard shortcuts");
    adw_dialog_set_content_width(dialog, 520);
    adw_dialog_set_content_height(dialog, 620);
    adw_dialog_present(dialog, row);
}

GtkWidget *page_input_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *layouts = group_new(page, "Keyboard layouts", "The first one is used after login. Super+Space switches between them.");
    GtkWidget *add = flat_button("list-add-symbolic", "Add a layout", TRUE);
    g_signal_connect(add, "clicked", G_CALLBACK(on_add), NULL);
    adw_preferences_group_set_header_suffix(layouts, add);
    g_signal_connect_object(andesite_settings(), "changed::keyboard-layouts", G_CALLBACK(fill_layouts), layouts, 0);
    fill_layouts(NULL, NULL, layouts);

    AdwPreferencesGroup *typing = group_new(page, "Typing", NULL);
    row_slider(typing, "Delay before a held key repeats", NULL, "keyboard-repeat-delay", 150, 1000, 50, NULL, NULL);
    row_slider(typing, "Repeat speed", NULL, "keyboard-repeat-rate", 5, 80, 5, NULL, NULL);
    row_button(typing, "Keyboard shortcuts", NULL, G_CALLBACK(on_shortcuts), NULL);

    AdwPreferencesGroup *mouse = group_new(page, "Mouse", NULL);
    row_slider(mouse, "Pointer speed", NULL, "pointer-speed", -1, 1, 0.1, NULL, NULL);
    row_switch(mouse, "Faster when moved quickly", "Pointer acceleration", "pointer-acceleration");
    row_switch(mouse, "Natural scrolling", "The page follows the direction of the wheel", "mouse-natural-scroll");
    row_switch(mouse, "Left-handed", "Swap the left and right button", "left-handed");

    AdwPreferencesGroup *pad = group_new(page, "Touchpad", NULL);
    row_switch(pad, "Tap to click", NULL, "touchpad-tap");
    row_switch(pad, "Natural scrolling", "The page follows the fingers", "touchpad-natural-scroll");
    row_switch(pad, "Use while typing", NULL, "touchpad-while-typing");
    return GTK_WIDGET(page);
}
