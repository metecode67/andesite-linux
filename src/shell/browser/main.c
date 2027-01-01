/* org.andesite.Browser: application, WebKit set-up, session. */
#include "browser.h"

const struct SearchEngine search_engines[] = {
    { "duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=%s" },
    { "startpage", "Startpage", "https://www.startpage.com/do/search?q=%s" },
    { "google", "Google", "https://www.google.com/search?q=%s" },
    { "bing", "Bing", "https://www.bing.com/search?q=%s" },
    { "ecosia", "Ecosia", "https://www.ecosia.org/search?q=%s" },
    { "wikipedia", "Wikipedia", "https://en.wikipedia.org/w/index.php?search=%s" },
    { NULL, NULL, NULL } };

static AdwApplication *app;
static WebKitWebContext *context;
static WebKitNetworkSession *normal, *hidden;
static WebKitSettings *settings;
static WebKitUserContentFilter *filter;
static guint save_id;
static gboolean restored, quitting, pruned;

GtkApplication *browser_app(void) { return GTK_APPLICATION(app); }
WebKitWebContext *browser_context(void) { return context; }
WebKitSettings *browser_settings(void) { return settings; }
WebKitUserContentFilter *browser_filter(void) { return filter; }

const char *browser_search_url(void)
{
    g_autofree char *id = pref_get("search", search_engines[0].id);
    for (int i = 0; search_engines[i].id; i++)
        if (g_str_equal(search_engines[i].id, id))
            return search_engines[i].url;
    return search_engines[0].url;
}

/* The private session lives as long as a private window uses it. */
WebKitNetworkSession *browser_session(gboolean private)
{
    if (!private)
        return normal;
    if (!hidden) {
        hidden = webkit_network_session_new_ephemeral();
        downloads_watch(hidden);
        webkit_website_data_manager_set_favicons_enabled(webkit_network_session_get_website_data_manager(hidden), TRUE);
    }
    return hidden;
}

/* --- Set-up --------------------------------------------------------------- */

static void on_filter(GObject *store, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    filter = webkit_user_content_filter_store_save_finish(WEBKIT_USER_CONTENT_FILTER_STORE(store), result, &error);
    if (!filter) {
        g_warning("content filter: %s", error->message);
    } else {
        /* Restored and already-open tabs were created before the filter finished compiling. */
        for (GList *l = gtk_application_get_windows(GTK_APPLICATION(app)); l; l = l->next) {
            if (!BROWSER_IS_WINDOW(l->data))
                continue;
            AdwTabView *tabs = browser_window_tabs(BROWSER_WINDOW(l->data));
            for (int i = 0; i < adw_tab_view_get_n_pages(tabs); i++) {
                AdwTabPage *page = adw_tab_view_get_nth_page(tabs, i);
                browser_tab_refresh_filter(BROWSER_TAB(adw_tab_page_get_child(page)));
            }
        }
    }
    g_object_unref(store);
}

static void set_up_webkit(void)
{
    g_autofree char *data = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *cache = g_build_filename(g_get_user_cache_dir(), "andesite-browser", NULL);
    g_autofree char *filters = g_build_filename(cache, "filters", NULL), *cookies = g_build_filename(data, "cookies.db", NULL);
    context = webkit_web_context_new();
    /* Sound: WebKit's sandbox knows PulseAudio's socket, not PipeWire's. It has to exist now, or no page starts. */
    g_autofree char *pipewire = g_build_filename(g_get_user_runtime_dir(), "pipewire-0", NULL);
    if (g_file_test(pipewire, G_FILE_TEST_EXISTS))
        webkit_web_context_add_path_to_sandbox(context, pipewire, FALSE);
    webkit_web_context_set_cache_model(context, WEBKIT_CACHE_MODEL_WEB_BROWSER);
    normal = webkit_network_session_new(data, cache);
    webkit_cookie_manager_set_persistent_storage(webkit_network_session_get_cookie_manager(normal), cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    webkit_network_session_set_itp_enabled(normal, TRUE); /* no cookies that follow across sites */
    webkit_website_data_manager_set_favicons_enabled(webkit_network_session_get_website_data_manager(normal), TRUE);
    downloads_watch(normal);

    settings = webkit_settings_new();
    g_object_set(settings, "enable-developer-extras", TRUE, "enable-smooth-scrolling", TRUE, "enable-back-forward-navigation-gestures", TRUE,
                 "javascript-can-open-windows-automatically", FALSE, "enable-mediasource", TRUE, "enable-encrypted-media", FALSE,
                 "default-font-family", "Inter", "sans-serif-font-family", "Inter", "monospace-font-family", "JetBrains Mono", NULL);
    /* andesite-session sets this where the processor draws: GL there would only add work. */
    if (g_strcmp0(g_getenv("GSK_RENDERER"), "cairo") == 0)
        webkit_settings_set_hardware_acceleration_policy(settings, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);

    g_autoptr(GBytes) rules = g_resources_lookup_data("/org/andesite/browser/filters.json", 0, NULL);
    g_mkdir_with_parents(filters, 0700);
    webkit_user_content_filter_store_save(webkit_user_content_filter_store_new(filters), "andesite", rules, NULL, on_filter, NULL);
}

/* --- Session -------------------------------------------------------------- */

static BrowserWindow *current(void);

static gboolean save_session(gpointer data)
{
    g_autoptr(GKeyFile) file = g_key_file_new();
    int n = 0;
    save_id = 0;
    /* A private-only launch must leave the last regular session untouched. */
    if (quitting || !current() || !pref_bool("restore", TRUE))
        return G_SOURCE_REMOVE;
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(app)); l; l = l->next) {
        if (!BROWSER_IS_WINDOW(l->data) || browser_window_is_private(l->data))
            continue;
        AdwTabView *tabs = browser_window_tabs(l->data);
        g_autoptr(GPtrArray) uris = g_ptr_array_new();
        int selected = 0;
        for (int i = 0; i < adw_tab_view_get_n_pages(tabs); i++) {
            AdwTabPage *page = adw_tab_view_get_nth_page(tabs, i);
            BrowserTab *tab = BROWSER_TAB(adw_tab_page_get_child(page));
            if (browser_tab_is_private(tab) || browser_tab_is_start(tab) || g_str_equal(browser_tab_uri(tab), "about:blank"))
                continue;
            if (page == adw_tab_view_get_selected_page(tabs))
                selected = uris->len;
            g_ptr_array_add(uris, (gpointer)browser_tab_uri(tab));
        }
        if (!uris->len)
            continue;
        g_autofree char *group = g_strdup_printf("Window %d", ++n);
        g_key_file_set_string_list(file, group, "tabs", (const char *const *)uris->pdata, uris->len);
        g_key_file_set_integer(file, group, "selected", selected);
    }
    store_save_session(file);
    return G_SOURCE_REMOVE;
}

void session_changed(void)
{
    if (!save_id && restored)
        save_id = g_timeout_add(1500, save_session, NULL);
}

void session_flush(void)
{
    if (save_id) {
        g_source_remove(save_id);
        save_session(NULL);
    }
}

typedef struct { GtkWidget *widget; guint remaining; char *error; } ClearData;

static void clear_data_done(GObject *source, GAsyncResult *result, gpointer data)
{
    ClearData *c = data;
    g_autoptr(GError) error = NULL;
    if (!webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(source), result, &error) && !c->error)
        c->error = g_strdup(error->message);
    if (--c->remaining)
        return;
    if (c->error)
        andesite_toast(c->widget, "%s", c->error);
    else
        andesite_toast(c->widget, "Cookies and site data are gone");
    g_free(c->error);
    g_object_unref(c->widget);
    g_free(c);
}

/* "Signs you out of all sites" includes the private session while it is alive. */
void browser_clear_website_data(GtkWidget *widget)
{
    if (!normal)
        return;
    ClearData *c = g_new0(ClearData, 1);
    c->widget = g_object_ref(widget);
    c->remaining = hidden ? 2 : 1;
    webkit_website_data_manager_clear(webkit_network_session_get_website_data_manager(normal), WEBKIT_WEBSITE_DATA_ALL, 0, NULL, clear_data_done, c);
    if (hidden)
        webkit_website_data_manager_clear(webkit_network_session_get_website_data_manager(hidden), WEBKIT_WEBSITE_DATA_ALL, 0, NULL, clear_data_done, c);
}

static gboolean restore_session(void)
{
    g_autoptr(GKeyFile) file = store_load_session();
    gboolean any = FALSE;
    if (!file)
        return FALSE;
    g_auto(GStrv) groups = g_key_file_get_groups(file, NULL);
    for (char **g = groups; *g; g++) {
        g_auto(GStrv) uris = g_key_file_get_string_list(file, *g, "tabs", NULL, NULL);
        if (!uris || !*uris)
            continue;
        BrowserWindow *w = browser_window_new(FALSE);
        for (char **u = uris; *u; u++) {
            BrowserTab *tab = browser_window_add(w, browser_tab_new(FALSE, NULL), FALSE, FALSE);
            browser_tab_open(tab, *u);
        }
        int selected = g_key_file_get_integer(file, *g, "selected", NULL);
        if (selected > 0 && selected < adw_tab_view_get_n_pages(browser_window_tabs(w)))
            adw_tab_view_set_selected_page(browser_window_tabs(w), adw_tab_view_get_nth_page(browser_window_tabs(w), selected));
        gtk_window_present(GTK_WINDOW(w));
        any = TRUE;
    }
    return any;
}

/* The windows of the last time, once: when the first window that is not private is wanted. A start with --private
 * must not count, or the tabs of the last time would be neither opened nor kept. */
static gboolean restore_once(void)
{
    if (restored)
        return FALSE;
    gboolean any = restore_session();
    restored = TRUE;
    return any;
}

/* --- Actions -------------------------------------------------------------- */

static BrowserWindow *new_window(gboolean private)
{
    BrowserWindow *w = browser_window_new(private);
    gtk_window_present(GTK_WINDOW(w));
    browser_window_open(w, NULL, TRUE);
    return w;
}

static void on_new_window(GSimpleAction *a, GVariant *p, gpointer data)
{
    if (!restore_once())
        new_window(FALSE);
}
static void on_private(GSimpleAction *a, GVariant *p, gpointer data) { new_window(TRUE); }

typedef struct { char *path, *uri; } OpenFile;

static void show_in_files(const char *path)
{
    g_autoptr(GVariant) target = g_variant_ref_sink(g_variant_new_string(path));
    g_action_group_activate_action(G_ACTION_GROUP(app), "show-file", target);
}

static void open_file_free(OpenFile *f)
{
    g_free(f->path);
    g_free(f->uri);
    g_free(f);
}

static void on_open_file_launched(GObject *source, GAsyncResult *result, gpointer data)
{
    OpenFile *f = data;
    g_autoptr(GError) error = NULL;
    if (!g_app_info_launch_default_for_uri_finish(result, &error))
        show_in_files(f->path);
    open_file_free(f);
}

static void on_open_file_type(GObject *source, GAsyncResult *result, gpointer data)
{
    OpenFile *f = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), result, &error);
    const char *type = info ? g_file_info_get_content_type(info) : NULL;
    /* A program that came from the web is shown in its folder, never started. */
    if (!type || g_content_type_is_unknown(type) ||
        (g_content_type_can_be_executable(type) && !g_content_type_is_a(type, "text/plain"))) {
        show_in_files(f->path);
        open_file_free(f);
        return;
    }
    g_app_info_launch_default_for_uri_async(f->uri, NULL, NULL, on_open_file_launched, f);
}

static void on_open_file(GSimpleAction *a, GVariant *p, gpointer data)
{
    OpenFile *f = g_new0(OpenFile, 1);
    f->path = g_strdup(g_variant_get_string(p, NULL));
    g_autoptr(GFile) file = g_file_new_for_path(f->path);
    f->uri = g_file_get_uri(file);
    if (!f->uri) {
        show_in_files(f->path);
        open_file_free(f);
        return;
    }
    g_file_query_info_async(file, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE, G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, NULL,
                            on_open_file_type, f);
}

typedef struct { char *folder; } ShowFile;

static void on_folder_launched(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_app_info_launch_default_for_uri_finish(result, &error);
}

static void launch_folder(const char *folder)
{
    g_app_info_launch_default_for_uri_async(folder, NULL, NULL, on_folder_launched, NULL);
}

static void on_show_file_replied(GObject *source, GAsyncResult *result, gpointer data)
{
    ShowFile *show = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    if (!reply)
        launch_folder(show->folder);
    g_free(show->folder);
    g_free(show);
}

static void on_show_file(GSimpleAction *a, GVariant *p, gpointer data)
{
    g_autoptr(GFile) file = g_file_new_for_path(g_variant_get_string(p, NULL)), dir = g_file_get_parent(file);
    if (!dir)
        return;
    g_autofree char *uri = g_file_get_uri(file), *folder = g_file_get_uri(dir);
    const char *const uris[] = { uri, NULL };
    GDBusConnection *bus = g_application_get_dbus_connection(G_APPLICATION(app));
    if (!bus) {
        launch_folder(folder);
        return;
    }
    ShowFile *show = g_new0(ShowFile, 1);
    show->folder = g_strdup(folder);
    g_dbus_connection_call(bus, "org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1",
                           "ShowItems", g_variant_new("(^ass)", uris, ""), NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, on_show_file_replied, show);
}

static void on_about(GSimpleAction *a, GVariant *p, gpointer data)
{
    g_autofree char *engine = g_strdup_printf("WebKitGTK %u.%u.%u", webkit_get_major_version(), webkit_get_minor_version(), webkit_get_micro_version());
    adw_show_about_dialog(GTK_WIDGET(gtk_application_get_active_window(GTK_APPLICATION(app))), "application-name", "Web Browser", "application-icon", "org.andesite.Browser",
        "version", ANDESITE_VERSION, "developer-name", "Andesite Linux", "comments", engine, "license-type", GTK_LICENSE_MIT_X11, NULL);
}

static void on_startup(GApplication *a, gpointer data)
{
    static const struct { const char *action; const char *keys[4]; } shortcuts[] = {
        { "win.new-tab", { "<Control>t" } }, { "app.new-window", { "<Control>n" } }, { "app.private", { "<Control><Shift>p", "<Control><Shift>n" } },
        { "win.close-tab", { "<Control>w", "<Control>F4" } }, { "win.reopen", { "<Control><Shift>t" } }, { "win.address", { "<Control>l", "<Alt>d", "F6" } },
        { "win.reload", { "<Control>r", "F5" } }, { "win.reload-all", { "<Control><Shift>r", "<Control>F5" } }, { "win.back", { "<Alt>Left" } },
        { "win.forward", { "<Alt>Right" } }, { "win.bookmark", { "<Control>d" } }, { "win.bookmarks", { "<Control><Shift>o" } }, { "win.history", { "<Control>h" } },
        { "win.find", { "<Control>f", "F3" } }, { "win.zoom-in", { "<Control>plus", "<Control>equal", "<Control>KP_Add" } },
        { "win.zoom-out", { "<Control>minus", "<Control>KP_Subtract" } }, { "win.zoom-reset", { "<Control>0", "<Control>KP_0" } }, { "win.print", { "<Control>p" } },
        { "win.fullscreen", { "F11" } }, { "win.preferences", { "<Control>comma" } }, { "win.inspect", { "<Control><Shift>i", "F12" } } };
    static const GActionEntry actions[] = { { "new-window", on_new_window }, { "private", on_private }, { "open-file", on_open_file, "s" },
        { "show-file", on_show_file, "s" }, { "about", on_about } };
    g_action_map_add_action_entries(G_ACTION_MAP(a), actions, G_N_ELEMENTS(actions), NULL);
    for (gsize i = 0; i < G_N_ELEMENTS(shortcuts); i++)
        gtk_application_set_accels_for_action(GTK_APPLICATION(a), shortcuts[i].action, (const char *const *)shortcuts[i].keys);
    for (int i = 1; i <= 9; i++) {
        g_autofree char *action = g_strdup_printf("win.tab(%d)", i), *key = g_strdup_printf("<Control>%d", i), *alt = g_strdup_printf("<Alt>%d", i);
        gtk_application_set_accels_for_action(GTK_APPLICATION(a), action, (const char *const[]){ key, alt, NULL });
    }
    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/org/andesite/browser/browser.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    store_init();
    set_up_webkit();
}

/* A window for links from outside: the last one used that is not private. */
static BrowserWindow *current(void)
{
    for (GList *l = gtk_application_get_windows(GTK_APPLICATION(app)); l; l = l->next)
        if (BROWSER_IS_WINDOW(l->data) && !browser_window_is_private(l->data))
            return l->data;
    return NULL;
}

typedef struct { GFile *file; char *arg; } OpenArg;

typedef struct {
    BrowserWindow *window;
    GPtrArray *args;
    guint next;
} OpenArgs;

static void open_arg_free(gpointer p)
{
    OpenArg *arg = p;
    g_object_unref(arg->file);
    g_free(arg->arg);
    g_free(arg);
}

static void open_next_arg(OpenArgs *o);

static void on_arg_queried(GObject *source, GAsyncResult *result, gpointer data)
{
    OpenArgs *o = data;
    OpenArg *arg = g_ptr_array_index(o->args, o->next);
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), result, &error);
    g_autofree char *uri = info ? g_file_get_uri(arg->file) : NULL;
    if (!uri)
        uri = address_from_input(arg->arg, browser_search_url());
    if (uri && gtk_window_get_application(GTK_WINDOW(o->window)))
        browser_window_open(o->window, uri, TRUE);
    o->next++;
    open_next_arg(o);
}

static void open_next_arg(OpenArgs *o)
{
    while (o->next < o->args->len && gtk_window_get_application(GTK_WINDOW(o->window))) {
        OpenArg *arg = g_ptr_array_index(o->args, o->next);
        if (!g_file_is_native(arg->file)) {
            g_autofree char *uri = address_from_input(arg->arg, browser_search_url());
            if (uri && o->window)
                browser_window_open(o->window, uri, TRUE);
            o->next++;
            continue;
        }
        g_file_query_info_async(arg->file, G_FILE_ATTRIBUTE_STANDARD_TYPE, G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT, NULL,
                                on_arg_queried, o);
        return;
    }
    g_clear_object(&o->window);
    g_ptr_array_unref(o->args);
    g_free(o);
}

static int on_command_line(GApplication *a, GApplicationCommandLine *line, gpointer data)
{
    GVariantDict *options = g_application_command_line_get_options_dict(line);
    gboolean private = g_variant_dict_contains(options, "private");
    gboolean force_new = g_variant_dict_contains(options, "new-window");
    gboolean was_restored = !private && restore_once();
    if (!private && !force_new && was_restored && !g_variant_dict_contains(options, G_OPTION_REMAINING))
        return 0;
    BrowserWindow *w = private ? NULL : current();
    if (private || !w || force_new)
        w = new_window(private);
    gtk_window_present(GTK_WINDOW(w));
    g_autofree const char **args = NULL;
    g_variant_dict_lookup(options, G_OPTION_REMAINING, "^a&ay", &args);
    if (!args || !args[0])
        return 0;
    OpenArgs *o = g_new0(OpenArgs, 1);
    o->window = g_object_ref(w);
    o->args = g_ptr_array_new_with_free_func(open_arg_free);
    for (int i = 0; args[i]; i++) {
        OpenArg *arg = g_new0(OpenArg, 1);
        arg->file = g_application_command_line_create_file_for_arg(line, args[i]);
        arg->arg = g_strdup(args[i]);
        g_ptr_array_add(o->args, arg);
    }
    open_next_arg(o);
    return 0;
}

static void on_window_removed(GtkApplication *a, GtkWindow *w, gpointer data)
{
    if (!BROWSER_IS_WINDOW(w))
        return;
    if (browser_window_is_private(BROWSER_WINDOW(w))) {
        /* Even if a download keeps WebKit alive, the next private window
         * starts with fresh cookies and an empty list of downloads. */
        for (GList *l = gtk_application_get_windows(a); l; l = l->next)
            if (l->data != w && BROWSER_IS_WINDOW(l->data) && browser_window_is_private(l->data))
                return;
        g_clear_object(&hidden);
        return;
    }
    /* Closing the last regular window preserves the session as it was. */
    gboolean last = TRUE;
    for (GList *l = gtk_application_get_windows(a); l; l = l->next)
        last &= !(BROWSER_IS_WINDOW(l->data) && !browser_window_is_private(l->data));
    if (last)
        quitting = TRUE;
    else
        session_changed();
}

static void prune_done(GObject *source, GAsyncResult *result, gpointer data)
{
    GApplication *a = G_APPLICATION(data);
    g_autoptr(GError) error = NULL;
    if (!store_prune_finish(result, &error) && error)
        g_warning("%s", error->message);
    g_application_release(a);
}

static gboolean prune_history(gpointer data)
{
    store_prune_async(prune_done, data);
    return G_SOURCE_REMOVE;
}

static void on_window_added(GtkApplication *a, GtkWindow *w, gpointer data)
{
    if (!BROWSER_IS_WINDOW(w))
        return;
    quitting = FALSE;
    if (!pruned) {
        pruned = TRUE;
        /* Even a quick close must not abandon the startup retention pass. */
        g_application_hold(G_APPLICATION(a));
        g_idle_add_full(G_PRIORITY_LOW, prune_history, a, NULL); /* after the first window */
    }
}

int main(int argc, char **argv)
{
    static const GOptionEntry options[] = {
        { "private", 0, 0, G_OPTION_ARG_NONE, NULL, "Open a private window", NULL },
        { "new-window", 0, 0, G_OPTION_ARG_NONE, NULL, "Open a new window", NULL },
        { G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, NULL, NULL, "[ADDRESS…]" },
        { NULL } };
    app = andesite_application_new("org.andesite.Browser", G_APPLICATION_HANDLES_COMMAND_LINE);
    g_application_add_main_option_entries(G_APPLICATION(app), options);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "command-line", G_CALLBACK(on_command_line), NULL);
    g_signal_connect(app, "window-added", G_CALLBACK(on_window_added), NULL);
    g_signal_connect(app, "window-removed", G_CALLBACK(on_window_removed), NULL);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    store_close();
    return status;
}
