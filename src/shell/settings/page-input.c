#include "settings.h"

/* --- Keyboard layouts ----------------------------------------------------- */

/* "us" or "us(intl)" with their names, from the XKB rules */
#define LAYOUT_TYPE_ITEM (layout_item_get_type())
G_DECLARE_FINAL_TYPE(LayoutItem, layout_item, LAYOUT, ITEM, GObject)
struct _LayoutItem {
    GObject parent_instance;
    char *id;
    char *title;
    char *fold;
};
G_DEFINE_FINAL_TYPE(LayoutItem, layout_item, G_TYPE_OBJECT)

static void layout_item_finalize(GObject *object)
{
    LayoutItem *l = LAYOUT_ITEM(object);
    g_free(l->id);
    g_free(l->title);
    g_free(l->fold);
    G_OBJECT_CLASS(layout_item_parent_class)->finalize(object);
}

static void layout_item_class_init(LayoutItemClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = layout_item_finalize;
}

static void layout_item_init(LayoutItem *l) {}

static void layouts_load_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    g_autofree char *text = NULL;
    GPtrArray *items = g_ptr_array_new_with_free_func(g_object_unref);
    if (g_file_get_contents("/usr/share/X11/xkb/rules/evdev.lst", &text, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
        char section = 0;
        for (int i = 0; lines[i]; i++) {
            if ((i & 63) == 0 && g_task_return_error_if_cancelled(task)) {
                g_ptr_array_unref(items);
                return;
            }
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
            LayoutItem *l = g_object_new(LAYOUT_TYPE_ITEM, NULL);
            char *colon = strstr(rest, ": ");
            if (section == 'v' && colon) {  /* "intl   us: English (US, intl.)" */
                *colon = 0;
                l->id = g_strdup_printf("%s(%s)", rest, line);
                l->title = g_strdup(colon + 2);
            } else {
                l->id = g_strdup(line);
                l->title = g_strdup(rest);
            }
            g_autofree char *both = g_strconcat(l->title, " ", l->id, NULL);
            l->fold = g_utf8_casefold(both, -1);
            g_ptr_array_add(items, l);
        }
    }
    g_task_return_pointer(task, items, (GDestroyNotify)g_ptr_array_unref);
}

/* The title of one layout, without parsing the whole file for the page itself.
 * The full list is only loaded when the Add layout dialog opens. */
static char *layout_title(const char *id)
{
    const char *open = strchr(id, '('), *close = open ? strchr(open + 1, ')') : NULL;
    g_autofree char *base = open ? g_strndup(id, open - id) : g_strdup(id);
    g_autofree char *variant = open && close ? g_strndup(open + 1, close - open - 1) : NULL;
    g_autofree char *text = NULL;
    if (g_file_get_contents("/usr/share/X11/xkb/rules/evdev.lst", &text, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
        char section = 0;
        for (int i = 0; lines[i]; i++) {
            char *line = g_strstrip(lines[i]);
            if (*line == '!') {
                section = g_str_has_prefix(line, "! layout") ? 'l' : g_str_has_prefix(line, "! variant") ? 'v' : 0;
                continue;
            }
            if (!section || (!variant && section != 'l') || (variant && section != 'v'))
                continue;
            char *rest = strpbrk(line, " \t");
            if (!rest)
                continue;
            *rest++ = 0;
            rest = g_strchug(rest);
            if (!variant) {
                if (g_str_equal(line, base))
                    return g_strdup(rest);
            } else {
                if (!g_str_equal(line, variant))
                    continue;
                char *colon = strstr(rest, ": ");
                if (colon && (size_t)(colon - rest) == strlen(base) && strncmp(rest, base, colon - rest) == 0)
                    return g_strdup(colon + 2);
            }
        }
    }
    return g_strdup(id);
}

static char *layouts_title(const char *layouts, const char *variants)
{
    g_auto(GStrv) names = g_strsplit(layouts ? layouts : "", ",", -1);
    g_auto(GStrv) vars = g_strsplit(variants ? variants : "", ",", -1);
    GString *title = g_string_new(NULL);
    for (int i = 0; names[i]; i++) {
        if (!*names[i])
            continue;
        g_autofree char *id = vars[i] && *vars[i]
            ? g_strdup_printf("%s(%s)", names[i], vars[i])
            : g_strdup(names[i]);
        g_autofree char *one = layout_title(id);
        if (title->len)
            g_string_append(title, ", ");
        g_string_append(title, one);
    }
    return g_string_free(title, FALSE);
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
        g_autofree char *variants = andesite_get_string("Locale", "KeyboardVariant", "");
        g_autofree char *title = layouts_title(system, variants);
        GtkWidget *row = adw_action_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "Same as the login screen");
        group_track(group, row);
    }
    for (int i = 0; now[i]; i++) {
        g_autofree char *title = layout_title(now[i]);
        GtkWidget *row = adw_action_row_new(), *remove = flat_button("list-remove-symbolic", "Remove", TRUE);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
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

static void on_locale_changed(gpointer group)
{
    fill_layouts(NULL, NULL, group);
}

typedef struct {
    GListStore *store;
    GtkFilter *filter;
    GtkSingleSelection *selection;
    char *needle;
} LayoutDialog;

static void layout_dialog_free(gpointer data)
{
    LayoutDialog *l = data;
    g_clear_object(&l->selection);
    g_clear_object(&l->filter);
    g_clear_object(&l->store);
    g_free(l->needle);
    g_free(l);
}

static gboolean layout_match(gpointer item, gpointer data)
{
    LayoutDialog *l = data;
    return !l->needle || !*l->needle || strstr(LAYOUT_ITEM(item)->fold, l->needle);
}

static void layout_search_changed(GtkSearchEntry *search, gpointer data)
{
    LayoutDialog *l = data;
    g_free(l->needle);
    const char *text = gtk_editable_get_text(GTK_EDITABLE(search));
    l->needle = *text ? g_utf8_casefold(text, -1) : NULL;
    gtk_filter_changed(l->filter, GTK_FILTER_CHANGE_DIFFERENT);
}

static void on_layout_row(GtkListView *view, guint position, gpointer dialog)
{
    LayoutDialog *l = g_object_get_data(G_OBJECT(dialog), "layout-dialog");
    g_autoptr(GObject) item = g_list_model_get_item(G_LIST_MODEL(l->selection), position);
    if (!item || !LAYOUT_IS_ITEM(item))
        return;
    change_layouts(LAYOUT_ITEM(item)->id, NULL, NULL);
    adw_dialog_close(dialog);
}

static void layout_row_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_top(label, 9);
    gtk_widget_set_margin_bottom(label, 9);
    gtk_widget_set_margin_start(label, 12);
    gtk_widget_set_margin_end(label, 12);
    gtk_list_item_set_child(item, label);
}

static void layout_row_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    LayoutItem *l = gtk_list_item_get_item(item);
    gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(item)), l->title);
    gtk_list_item_set_accessible_label(item, l->title);
}

static void on_layouts_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(AdwDialog) dialog = data;
    LayoutDialog *l = g_object_get_data(G_OBJECT(dialog), "layout-dialog");
    GPtrArray *items = g_task_propagate_pointer(G_TASK(result), NULL);
    if (!items)
        return;
    if (!l) {
        g_ptr_array_unref(items);
        return;
    }
    g_list_store_splice(l->store, 0, g_list_model_get_n_items(G_LIST_MODEL(l->store)), (gpointer *)items->pdata, items->len);
    g_ptr_array_unref(items);
}

static void on_layout_closed(AdwDialog *dialog, gpointer data)
{
    GCancellable *cancel = g_object_get_data(G_OBJECT(dialog), "cancel");
    if (cancel)
        g_cancellable_cancel(cancel);
}

static void on_add(GtkButton *button, gpointer data)
{
    g_auto(GStrv) now = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    if (g_strv_length(now) >= 4) {
        andesite_toast(GTK_WIDGET(button), "Four layouts at most: remove one first");
        return;
    }
    LayoutDialog *l = g_new0(LayoutDialog, 1);
    l->store = g_list_store_new(LAYOUT_TYPE_ITEM);
    l->filter = GTK_FILTER(g_object_ref_sink(gtk_custom_filter_new(layout_match, l, NULL)));
    GtkFilterListModel *filtered = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(l->store)), g_object_ref(l->filter));
    l->selection = gtk_single_selection_new(G_LIST_MODEL(filtered));
    gtk_single_selection_set_autoselect(l->selection, FALSE);
    gtk_single_selection_set_can_unselect(l->selection, TRUE);
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(layout_row_setup), NULL);
    g_signal_connect(factory, "bind", G_CALLBACK(layout_row_bind), NULL);
    GtkWidget *list = gtk_list_view_new(GTK_SELECTION_MODEL(g_object_ref(l->selection)), factory);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(list), TRUE);

    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new(), *search = gtk_search_entry_new();
    GtkWidget *scroll = gtk_scrolled_window_new();
    g_object_set_data_full(G_OBJECT(dialog), "layout-dialog", l, layout_dialog_free);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), "Language or layout");
    andesite_label(search, "Search language or layout");
    g_signal_connect(search, "search-changed", G_CALLBACK(layout_search_changed), l);
    gtk_widget_set_hexpand(search, TRUE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), search);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroll);
    adw_dialog_set_child(dialog, view);
    adw_dialog_set_title(dialog, "Add a keyboard layout");
    adw_dialog_set_content_width(dialog, 440);
    adw_dialog_set_content_height(dialog, 540);
    g_signal_connect(list, "activate", G_CALLBACK(on_layout_row), dialog);
    g_signal_connect(dialog, "closed", G_CALLBACK(on_layout_closed), NULL);
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(dialog), "cancel", cancel, g_object_unref);
    adw_dialog_present(dialog, GTK_WIDGET(button));
    gtk_widget_grab_focus(search);

    GTask *task = g_task_new(NULL, cancel, on_layouts_loaded, g_object_ref(dialog));
    g_task_run_in_thread(task, layouts_load_thread);
    g_object_unref(task);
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
    andesite_watch("Locale", layouts, on_locale_changed, layouts);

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
