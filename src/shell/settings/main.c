/* Andesite Settings */
#include "settings.h"

typedef struct {
    AdwApplicationWindow *window;
    AdwNavigationSplitView *split;
    AdwNavigationPage *content;
    AdwHeaderBar *header;
    GtkStack *stack;
    GtkListBox *list, *results;
    GtkStack *side;
    GtkSearchEntry *search;
} App;
static App app;

static const struct { const char *id; GtkWidget *(*create)(void); } pages[] = {
#define X(name) { #name, page_##name##_new },
    PAGES(X)
#undef X
};
/* A thin line above the first page of each of these groups */
static const char *const group_starts[] = { "display", "sound", "apps", "users", "storage", NULL };

static const AndesiteSettingsEntry *entry_of(const char *id)
{
    for (const AndesiteSettingsEntry *e = andesite_settings_index(); e->page; e++)
        if (g_str_equal(e->page, id))
            return e; /* the first one is the page itself */
    return NULL;
}

static void show_page(const char *id)
{
    const AndesiteSettingsEntry *entry = entry_of(id);
    if (!entry)
        return;
    if (!gtk_stack_get_child_by_name(app.stack, id))
        for (guint i = 0; i < G_N_ELEMENTS(pages); i++)
            if (g_str_equal(pages[i].id, id))
                gtk_stack_add_named(app.stack, pages[i].create(), id);
    gtk_stack_set_visible_child_name(app.stack, id);
    adw_navigation_page_set_title(app.content, entry->title);
    adw_navigation_split_view_set_show_content(app.split, TRUE);

    GtkListBoxRow *row;
    for (int i = 0; (row = gtk_list_box_get_row_at_index(app.list, i)); i++)
        if (g_str_equal(g_object_get_data(G_OBJECT(row), "page"), id) && !gtk_list_box_row_is_selected(row))
            gtk_list_box_select_row(app.list, row);
}

static GtkWidget *side_row(const char *page, const char *title, const char *detail, const char *icon)
{
    GtkWidget *row = gtk_list_box_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *label = gtk_label_new(title);
    gtk_widget_set_margin_top(box, 9);
    gtk_widget_set_margin_bottom(box, 9);
    gtk_widget_set_margin_start(box, 6);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_box_append(GTK_BOX(texts), label);
    if (detail) {
        GtkWidget *small = gtk_label_new(detail);
        gtk_label_set_xalign(GTK_LABEL(small), 0);
        gtk_widget_add_css_class(small, "caption");
        gtk_widget_add_css_class(small, "dim-label");
        gtk_box_append(GTK_BOX(texts), small);
    }
    gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(icon));
    gtk_box_append(GTK_BOX(box), texts);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_object_set_data_full(G_OBJECT(row), "page", g_strdup(page), g_free);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
    return row;
}

static void on_row_selected(GtkListBox *list, GtkListBoxRow *row, gpointer data)
{
    if (row)
        show_page(g_object_get_data(G_OBJECT(row), "page"));
}

static void on_row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer data)
{
    g_autofree char *page = g_strdup(g_object_get_data(G_OBJECT(row), "page"));
    show_page(page);
    if (list == app.results)
        gtk_editable_set_text(GTK_EDITABLE(app.search), "");
}

static void add_matches(char *const *words, int score)
{
    for (const AndesiteSettingsEntry *e = andesite_settings_index(); e->page; e++) {
        if (andesite_settings_match_score(e, words) != score)
            continue;
        const AndesiteSettingsEntry *page = entry_of(e->page);
        gtk_list_box_append(app.results, side_row(e->page, e->title, e == page ? NULL : page->title, page->icon));
    }
}

static void on_search(GtkSearchEntry *search, gpointer data)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(search));
    gtk_stack_set_visible_child(app.side, gtk_widget_get_ancestor(GTK_WIDGET(*text ? app.results : app.list), GTK_TYPE_SCROLLED_WINDOW));
    gtk_list_box_remove_all(app.results);
    if (!*text)
        return;
    g_auto(GStrv) words = g_str_tokenize_and_fold(text, NULL, NULL);
    for (int score = 2; score >= 1; score--)
        add_matches(words, score);
}

static void on_search_activate(GtkSearchEntry *search, gpointer data)
{
    /* GtkSearchEntry delays search-changed. Return must answer the text the
     * user just finished typing, not the previous results. Do not build widgets
     * only to throw them away after opening the winning page. */
    const char *text = gtk_editable_get_text(GTK_EDITABLE(search));
    if (!*text)
        return;
    g_auto(GStrv) words = g_str_tokenize_and_fold(text, NULL, NULL);
    const AndesiteSettingsEntry *best = NULL;
    int best_score = 0;
    for (const AndesiteSettingsEntry *e = andesite_settings_index(); e->page; e++) {
        int score = andesite_settings_match_score(e, words);
        if (score > best_score) {
            best = e;
            best_score = score;
            if (score == 2) /* first title hit in index order */
                break;
        }
    }
    if (best) {
        show_page(best->page);
        gtk_editable_set_text(GTK_EDITABLE(search), "");
    }
}

static gboolean on_find(GtkWidget *widget, GVariant *args, gpointer data)
{
    adw_navigation_split_view_set_show_content(app.split, FALSE);
    return gtk_widget_grab_focus(GTK_WIDGET(app.search));
}

static void list_header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
    gboolean start = before && g_strv_contains(group_starts, g_object_get_data(G_OBJECT(row), "page"));
    gtk_list_box_row_set_header(row, start ? gtk_separator_new(GTK_ORIENTATION_HORIZONTAL) : NULL);
}

static GtkWidget *side_list(GtkListBox **list)
{
    GtkWidget *scroll = gtk_scrolled_window_new();
    *list = GTK_LIST_BOX(gtk_list_box_new());
    gtk_widget_add_css_class(GTK_WIDGET(*list), "navigation-sidebar");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), GTK_WIDGET(*list));
    g_signal_connect(*list, "row-activated", G_CALLBACK(on_row_activated), NULL);
    return scroll;
}

static void create_window(GtkApplication *application)
{
    app.window = ADW_APPLICATION_WINDOW(adw_application_window_new(application));
    gtk_window_set_title(GTK_WINDOW(app.window), "Settings");
    gtk_window_set_icon_name(GTK_WINDOW(app.window), "org.andesite.Settings");
    gtk_window_set_default_size(GTK_WINDOW(app.window), 1020, 720);
    gtk_widget_set_size_request(GTK_WIDGET(app.window), 360, 300);

    /* Sidebar */
    GtkWidget *side_view = adw_toolbar_view_new();
    app.search = GTK_SEARCH_ENTRY(gtk_search_entry_new());
    gtk_search_entry_set_placeholder_text(app.search, "Search settings");
    andesite_label(app.search, "Search settings");
    gtk_widget_set_margin_start(GTK_WIDGET(app.search), 12);
    gtk_widget_set_margin_end(GTK_WIDGET(app.search), 12);
    gtk_widget_set_margin_bottom(GTK_WIDGET(app.search), 6);
    app.side = GTK_STACK(gtk_stack_new());
    gtk_stack_add_child(app.side, side_list(&app.list));
    gtk_stack_add_child(app.side, side_list(&app.results));
    gtk_list_box_set_selection_mode(app.results, GTK_SELECTION_NONE);
    GtkWidget *empty = gtk_label_new("Nothing found");
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_widget_set_margin_top(empty, 24);
    gtk_list_box_set_placeholder(app.results, empty);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(side_view), adw_header_bar_new());
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(side_view), GTK_WIDGET(app.search));
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(side_view), GTK_WIDGET(app.side));
    for (guint i = 0; i < G_N_ELEMENTS(pages); i++) {
        const AndesiteSettingsEntry *e = entry_of(pages[i].id);
        gtk_list_box_append(app.list, side_row(e->page, e->title, NULL, e->icon));
    }
    gtk_list_box_set_header_func(app.list, list_header, NULL, NULL);

    /* Content */
    GtkWidget *view = adw_toolbar_view_new(), *toasts = adw_toast_overlay_new();
    app.stack = GTK_STACK(gtk_stack_new());
    gtk_stack_set_transition_type(app.stack, GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_vhomogeneous(app.stack, FALSE);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(app.stack));
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), view);

    app.split = ADW_NAVIGATION_SPLIT_VIEW(adw_navigation_split_view_new());
    app.content = adw_navigation_page_new(toasts, "Settings");
    adw_navigation_split_view_set_sidebar(app.split, adw_navigation_page_new(side_view, "Settings"));
    adw_navigation_split_view_set_content(app.split, app.content);
    adw_navigation_split_view_set_min_sidebar_width(app.split, 240);
    adw_navigation_split_view_set_max_sidebar_width(app.split, 280);
    adw_application_window_set_content(app.window, GTK_WIDGET(app.split));

    AdwBreakpoint *narrow = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 640sp"));
    GValue yes = G_VALUE_INIT;
    g_value_init(&yes, G_TYPE_BOOLEAN);
    g_value_set_boolean(&yes, TRUE);
    adw_breakpoint_add_setter(narrow, G_OBJECT(app.split), "collapsed", &yes);
    adw_application_window_add_breakpoint(app.window, narrow);

    g_signal_connect(app.list, "row-selected", G_CALLBACK(on_row_selected), NULL);
    g_signal_connect(app.search, "search-changed", G_CALLBACK(on_search), NULL);
    g_signal_connect(app.search, "activate", G_CALLBACK(on_search_activate), NULL);
    GtkEventController *keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
        gtk_shortcut_new(gtk_shortcut_trigger_parse_string("<Control>f"), gtk_callback_action_new(on_find, NULL, NULL)));
    gtk_widget_add_controller(GTK_WIDGET(app.window), keys);
    g_object_add_weak_pointer(G_OBJECT(app.window), (gpointer *)&app.window);
}

/* Show the window on one page. A page named on the command line is built instead of the
 * default one, so opening Settings on a page does not start the Network page on the way. */
static void open_page(GtkApplication *application, const char *id)
{
    gboolean requested = id && *id && entry_of(id);
    if (!requested)
        id = "network";
    gboolean fresh = !app.window;
    if (fresh) {
        create_window(application);
        show_page(id);
    }
    gtk_window_present(GTK_WINDOW(app.window));
    if (!fresh && requested)
        show_page(id);
}

static void on_activate(GtkApplication *application, gpointer data)
{
    open_page(application, NULL);
}

/* andesite-settings:display, also written andesite-settings://display/ */
static void on_open(GApplication *application, GFile **files, int n, const char *hint, gpointer data)
{
    g_autofree char *uri = g_file_get_uri(files[0]);
    const char *page = strchr(uri, ':');
    g_autofree char *id = g_strdup(page ? page + 1 + strspn(page + 1, "/") : "");
    g_strdelimit(id, "/?#", '\0');
    open_page(GTK_APPLICATION(application), id);
}

static void on_page_action(GSimpleAction *action, GVariant *target, gpointer application)
{
    open_page(GTK_APPLICATION(application), g_variant_get_string(target, NULL));
}

int main(int argc, char **argv)
{
    g_autoptr(AdwApplication) application = andesite_application_new("org.andesite.Settings", G_APPLICATION_HANDLES_OPEN);
    g_autoptr(GSimpleAction) action = g_simple_action_new("page", G_VARIANT_TYPE_STRING);
    g_signal_connect(action, "activate", G_CALLBACK(on_page_action), application);
    g_action_map_add_action(G_ACTION_MAP(application), G_ACTION(action));
    g_signal_connect(application, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(application, "open", G_CALLBACK(on_open), NULL);
    return g_application_run(G_APPLICATION(application), argc, argv);
}
