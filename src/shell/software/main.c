#include "software.h"

static struct {
    GtkWindow *window;
    AdwNavigationView *nav;
    AdwViewStack *stack;
    AdwViewStackPage *updates;
    GtkWidget *content, *search, *entry, *button;
} ui;

void push_page(AdwNavigationPage *page) { adw_navigation_view_push(ui.nav, page); }
void show_details(const char *package) { push_page(details_page_new(package, FALSE)); }

static void on_refresh_action(GSimpleAction *action, GVariant *param, gpointer data)
{
    if (ui.window)
        store_start(GTK_WIDGET(ui.window), "Refresh", NULL, "refresh", "Check for updates");
}

static void sync_badge(gpointer data)
{
    adw_view_stack_page_set_badge_number(ui.updates, (guint)andesite_get_int("Packages", "Updates", 0));
    adw_view_stack_page_set_needs_attention(ui.updates, andesite_get_int("Packages", "Updates", 0) > 0);
}

static void on_search_changed(GtkSearchEntry *entry, gpointer data)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    search_set_text(ui.search, text);
    gtk_stack_set_visible_child(GTK_STACK(ui.content), *text ? ui.search : GTK_WIDGET(ui.stack));
}

static void on_tab(AdwViewStack *stack, GParamSpec *pspec, gpointer data)
{
    gtk_editable_set_text(GTK_EDITABLE(ui.entry), "");
}

static void on_search_mode(GtkSearchBar *bar, GParamSpec *pspec, gpointer data)
{
    if (gtk_search_bar_get_search_mode(bar))
        gtk_widget_grab_focus(ui.entry);
}

static void open_wanted(gpointer data);

/* Only the button exists until the user asks for another distribution. */
static void cross_start(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    char *argv[] = { "/usr/bin/andesite-cross", "software", data ? "enable" : NULL, NULL };
    GError *error = NULL;
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, &error))
        g_task_return_error(task, error);
    else
        g_task_return_boolean(task, TRUE);
}

static void cross_open(GtkButton *button, gpointer data);

static void cross_finished(gpointer data)
{
    gboolean ok;
    if (store_take_result("cross-enable", &ok) && ok)
        cross_open(GTK_BUTTON(data), GINT_TO_POINTER(1));
}

static void cross_enable(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    if (!g_str_equal(response, "enable"))
        return;
    const char *packages[] = { "andesite-cross", NULL };
    store_start(GTK_WIDGET(data), "Install", packages, "cross-enable", "Enable other distributions");
}

static void cross_started(GObject *source, GAsyncResult *result, gpointer data)
{
    GtkWidget *button = GTK_WIDGET(source);
    g_autoptr(GError) error = NULL;
    gtk_widget_set_sensitive(button, TRUE);
    if (g_task_propagate_boolean(G_TASK(result), &error) || !gtk_widget_get_root(button))
        return;
    if (!g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT)) {
        andesite_toast(button, "%s", error->message);
        return;
    }
    AdwDialog *d = adw_alert_dialog_new("Enable Other Distributions?",
        "Install the optional tools and download the Debian trixie runtime for your account. Foreign programs have access to your files and desktop session.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "Cancel", "enable", "Enable", NULL);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
    g_signal_connect_object(d, "response", G_CALLBACK(cross_enable), button, 0);
    adw_dialog_present(d, button);
}

static void cross_open(GtkButton *button, gpointer data)
{
    if (!g_object_get_data(G_OBJECT(button), "cross-watch")) {
        g_object_set_data(G_OBJECT(button), "cross-watch", GINT_TO_POINTER(1));
        store_watch(button, cross_finished, button);
    }
    if (store_job("cross-enable")) {
        andesite_toast(GTK_WIDGET(button), "Enabling other distributions…");
        return;
    }
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    g_autoptr(GTask) task = g_task_new(button, NULL, cross_started, NULL);
    g_task_set_task_data(task, data, NULL);
    g_task_run_in_thread(task, cross_start);
}

static void create_window(GtkApplication *app)
{
    ui.window = GTK_WINDOW(adw_application_window_new(app));
    gtk_window_set_title(ui.window, "Software");
    gtk_window_set_icon_name(ui.window, "org.andesite.Software");
    gtk_window_set_default_size(ui.window, 1040, 740);
    gtk_widget_set_size_request(GTK_WIDGET(ui.window), 360, 300);

    ui.stack = ADW_VIEW_STACK(adw_view_stack_new());
    adw_view_stack_add_titled_with_icon(ui.stack, explore_new(), "explore", "Explore", "system-software-install-symbolic");
    adw_view_stack_add_titled_with_icon(ui.stack, installed_new(), "installed", "Installed", "view-app-grid-symbolic");
    ui.updates = adw_view_stack_add_titled_with_icon(ui.stack, updates_new(), "updates", "Updates", "software-update-available-symbolic");
    ui.search = search_new();
    ui.content = gtk_stack_new();
    gtk_stack_add_child(GTK_STACK(ui.content), GTK_WIDGET(ui.stack));
    gtk_stack_add_child(GTK_STACK(ui.content), ui.search);

    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new(), *switcher = adw_view_switcher_new(), *bar = gtk_search_bar_new();
    GtkWidget *bottom = adw_view_switcher_bar_new(), *clamp = adw_clamp_new();
    adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ui.stack);
    adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), switcher);
    adw_view_switcher_bar_set_stack(ADW_VIEW_SWITCHER_BAR(bottom), ui.stack);
    ui.button = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(ui.button), "system-search-symbolic");
    gtk_widget_set_tooltip_text(ui.button, "Search");
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), ui.button);
    GtkWidget *other = gtk_button_new_from_icon_name("system-software-install-symbolic");
    gtk_widget_set_tooltip_text(other, "Other Distributions");
    andesite_label(other, "Other Distributions");
    g_signal_connect(other, "clicked", G_CALLBACK(cross_open), NULL);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), other);
    ui.entry = gtk_search_entry_new();
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(ui.entry), 0); /* search_set_text debounces */
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(ui.entry), "Search apps and other software");
    andesite_label(ui.entry, "Search apps and other software");
    gtk_widget_set_hexpand(ui.entry, TRUE);
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 520);
    adw_clamp_set_child(ADW_CLAMP(clamp), ui.entry);
    gtk_search_bar_set_child(GTK_SEARCH_BAR(bar), clamp);
    gtk_search_bar_connect_entry(GTK_SEARCH_BAR(bar), GTK_EDITABLE(ui.entry));
    gtk_search_bar_set_key_capture_widget(GTK_SEARCH_BAR(bar), GTK_WIDGET(ui.window)); /* just start typing */
    g_object_bind_property(ui.button, "active", bar, "search-mode-enabled", G_BINDING_BIDIRECTIONAL);
    g_signal_connect(ui.entry, "search-changed", G_CALLBACK(on_search_changed), NULL);
    g_signal_connect(bar, "notify::search-mode-enabled", G_CALLBACK(on_search_mode), NULL);
    g_signal_connect(ui.stack, "notify::visible-child", G_CALLBACK(on_tab), NULL);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), bar);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(view), bottom);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), ui.content);

    ui.nav = ADW_NAVIGATION_VIEW(adw_navigation_view_new());
    adw_navigation_view_add(ui.nav, adw_navigation_page_new_with_tag(view, "Software", "main"));
    GtkWidget *toasts = adw_toast_overlay_new();
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), GTK_WIDGET(ui.nav));
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(ui.window), toasts);

    /* The tabs move to the bottom when the window is narrow. */
    AdwBreakpoint *narrow = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 560sp"));
    GValue yes = G_VALUE_INIT, none = G_VALUE_INIT;
    g_value_init(&yes, G_TYPE_BOOLEAN);
    g_value_set_boolean(&yes, TRUE);
    g_value_init(&none, GTK_TYPE_WIDGET);
    adw_breakpoint_add_setter(narrow, G_OBJECT(bottom), "reveal", &yes);
    adw_breakpoint_add_setter(narrow, G_OBJECT(header), "title-widget", &none);
    adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(ui.window), narrow);
    andesite_watch("Packages", ui.window, sync_badge, NULL);
    store_watch(ui.window, open_wanted, NULL);
}

static void show_window(GtkApplication *app)
{
    if (!ui.window) {
        create_window(app);
        g_object_add_weak_pointer(G_OBJECT(ui.window), (gpointer *)&ui.window);
    }
    gtk_window_present(ui.window);
}

static void on_activate(GtkApplication *app, gpointer data) { show_window(app); }

/* andesite-software:updates, :info?package=NAME, :info?app=ID.desktop, :remove?app=ID.desktop */
static struct { char *app, *package; gboolean remove; } wanted;

/* The package of an app is known only once the list of apps is here. */
static void open_wanted(gpointer data)
{
    if (!store_ready() || !(wanted.app || wanted.package) || !ui.window)
        return;
    g_autofree char *app = g_steal_pointer(&wanted.app), *package = g_steal_pointer(&wanted.package);
    for (guint i = 0; app && !package && i < store_apps()->len; i++) {
        App *a = g_ptr_array_index(store_apps(), i);
        if (g_str_equal(a->id, app))
            package = g_strdup(a->package);
    }
    if (package)
        push_page(details_page_new(package, wanted.remove));
    else
        andesite_toast(GTK_WIDGET(ui.nav), "This app did not come from a package");
}

static void open_uri(const char *uri)
{
    const char *what = uri + strlen("andesite-software:"), *query = strchr(what, '?');
    g_autofree char *page = g_strndup(what, query ? (gsize)(query - what) : strlen(what));
    if (query) {
        g_autoptr(GHashTable) q = g_uri_parse_params(query + 1, -1, "&", G_URI_PARAMS_NONE, NULL);
        g_free(wanted.app);
        g_free(wanted.package);
        wanted.app = q ? g_strdup(g_hash_table_lookup(q, "app")) : NULL;
        wanted.package = q ? g_strdup(g_hash_table_lookup(q, "package")) : NULL;
        wanted.remove = g_str_equal(page, "remove");
        open_wanted(NULL);
    } else if (adw_view_stack_get_child_by_name(ui.stack, page)) {
        adw_navigation_view_pop_to_tag(ui.nav, "main");
        adw_view_stack_set_visible_child_name(ui.stack, page);
    }
}

static int on_command_line(GApplication *app, GApplicationCommandLine *cl, gpointer data)
{
    GVariantDict *o = g_application_command_line_get_options_dict(cl);
    const char *text;
    g_auto(GStrv) files = NULL;
    show_window(GTK_APPLICATION(app));
    if (g_variant_dict_lookup(o, "details", "&s", &text)) {
        adw_navigation_view_pop_to_tag(ui.nav, "main");
        show_details(text);
    } else if (g_variant_dict_lookup(o, "search", "&s", &text)) {
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.button), TRUE);
        gtk_editable_set_text(GTK_EDITABLE(ui.entry), text);
    } else if (g_variant_dict_contains(o, "updates"))
        adw_view_stack_set_visible_child_name(ui.stack, "updates");
    else if (g_variant_dict_contains(o, "installed"))
        adw_view_stack_set_visible_child_name(ui.stack, "installed");
    if (g_variant_dict_lookup(o, G_OPTION_REMAINING, "^aay", &files))
        for (char **f = files; *f; f++) {
            if (g_str_has_prefix(*f, "andesite-software:")) {
                open_uri(*f);
                continue;
            }
            g_autoptr(GFile) file = g_application_command_line_create_file_for_arg(cl, *f);
            g_autofree char *path = g_file_get_path(file);
            if (path)
                push_page(file_page_new(path));
        }
    return 0;
}

int main(int argc, char **argv)
{
    static const GOptionEntry options[] = {
        { "details", 0, 0, G_OPTION_ARG_STRING, NULL, "Show the page of a package", "PACKAGE" },
        { "search", 0, 0, G_OPTION_ARG_STRING, NULL, "Search for something", "TEXT" },
        { "updates", 0, 0, G_OPTION_ARG_NONE, NULL, "Show updates", NULL },
        { "installed", 0, 0, G_OPTION_ARG_NONE, NULL, "Show what is installed", NULL },
        { G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, NULL, NULL, "[FILE.qpk]" },
        { NULL }
    };
    static const GActionEntry actions[] = { { "refresh", on_refresh_action } };
    andesite_early_init();
    g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Software", G_APPLICATION_HANDLES_COMMAND_LINE);
    g_application_add_main_option_entries(G_APPLICATION(app), options);
    g_action_map_add_action_entries(G_ACTION_MAP(app), actions, G_N_ELEMENTS(actions), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "command-line", G_CALLBACK(on_command_line), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
