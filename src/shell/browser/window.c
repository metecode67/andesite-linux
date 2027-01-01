/* The browser window: tabs, address bar, menu, shortcuts. */
#include "browser.h"

struct _BrowserWindow {
    AdwApplicationWindow parent;
    gboolean private, quiet, closing;
    AdwTabView *tabs;
    GtkWidget *view, *back, *forward, *reload, *entry, *star, *zoom, *downloads;
    GtkWidget *popover, *list;       /* suggestions */
    GtkWidget *info;                 /* site information popover */
    GSList *closed;                  /* addresses of closed tabs */
    GCancellable *suggest_cancel;
    guint suggest_generation;
};
G_DEFINE_FINAL_TYPE(BrowserWindow, browser_window, ADW_TYPE_APPLICATION_WINDOW)

gboolean browser_window_is_private(BrowserWindow *self) { return self->private; }
AdwTabView *browser_window_tabs(BrowserWindow *self) { return self->tabs; }

static BrowserTab *front(BrowserWindow *self)
{
    AdwTabPage *page = adw_tab_view_get_selected_page(self->tabs);
    return page ? BROWSER_TAB(adw_tab_page_get_child(page)) : NULL;
}

/* --- Showing the state of the tab in front ---------------------------------- */

static void update_address(BrowserWindow *self)
{
    BrowserTab *tab = front(self);
    if (!tab || self->closing)
        return;
    WebKitWebView *v = browser_tab_view(tab);
    const char *uri = browser_tab_uri(tab);
    gboolean start = browser_tab_is_start(tab), web = g_str_has_prefix(uri, "http"), secure = g_str_has_prefix(uri, "https:") && !browser_tab_has_problem(tab);
    /* Never overwrite what somebody is typing. */
    gboolean typing = gtk_widget_get_state_flags(self->entry) & GTK_STATE_FLAG_FOCUS_WITHIN && g_object_get_data(G_OBJECT(self->entry), "edited");
    if (!typing) {
        g_autofree char *shown = address_for_display(uri);
        self->quiet = TRUE;
        gtk_editable_set_text(GTK_EDITABLE(self->entry), shown);
        self->quiet = FALSE;
    }
    gtk_entry_set_icon_from_icon_name(GTK_ENTRY(self->entry), GTK_ENTRY_ICON_PRIMARY,
        start ? "system-search-symbolic" : secure ? "channel-secure-symbolic" : web ? "channel-insecure-symbolic" : "text-x-generic-symbolic");
    gtk_entry_set_icon_activatable(GTK_ENTRY(self->entry), GTK_ENTRY_ICON_PRIMARY, !start);
    gtk_entry_set_icon_tooltip_text(GTK_ENTRY(self->entry), GTK_ENTRY_ICON_PRIMARY, start ? NULL : secure ? "The connection is encrypted" : "The connection is not encrypted");
    if (web && !secure) gtk_widget_add_css_class(self->entry, "insecure");
    else gtk_widget_remove_css_class(self->entry, "insecure");

    gboolean loading = v && !start && webkit_web_view_is_loading(v);
    gtk_button_set_icon_name(GTK_BUTTON(self->reload), loading ? "process-stop-symbolic" : "view-refresh-symbolic");
    gtk_widget_set_tooltip_text(self->reload, loading ? "Stop" : "Reload");
    gtk_widget_set_sensitive(self->reload, !start);
    gtk_widget_set_sensitive(self->back, v && webkit_web_view_can_go_back(v));
    gtk_widget_set_sensitive(self->forward, v && webkit_web_view_can_go_forward(v));
    gboolean marked = web && store_is_bookmark(uri);
    gtk_button_set_icon_name(GTK_BUTTON(self->star), marked ? "starred-symbolic" : "non-starred-symbolic");
    gtk_widget_set_tooltip_text(self->star, marked ? "Remove bookmark" : "Add bookmark");
    gtk_widget_set_visible(self->star, web);
    double zoom = v ? webkit_web_view_get_zoom_level(v) : 1;
    g_autofree char *percent = g_strdup_printf("%.0f%%", zoom * 100);
    gtk_button_set_label(GTK_BUTTON(self->zoom), percent);
    gtk_widget_set_visible(self->zoom, !start && ABS(zoom - 1) > 0.01);

    g_autofree char *title = browser_tab_title(tab), *full = g_strdup_printf(self->private ? "%s (private)" : "%s", title);
    gtk_window_set_title(GTK_WINDOW(self), full);
}

static void on_tab_changed(BrowserTab *tab, BrowserWindow *self)
{
    if (self->closing)
        return;
    AdwTabPage *page = adw_tab_view_get_page(self->tabs, GTK_WIDGET(tab));
    WebKitWebView *v = browser_tab_view(tab);
    gboolean start = browser_tab_is_start(tab);
    g_autofree char *title = browser_tab_title(tab), *tip = g_markup_escape_text(browser_tab_uri(tab), -1);
    adw_tab_page_set_title(page, title);
    adw_tab_page_set_tooltip(page, tip);
    adw_tab_page_set_loading(page, v && !start && webkit_web_view_is_loading(v));
    GdkTexture *favicon = v && !start ? webkit_web_view_get_favicon(v) : NULL;
    adw_tab_page_set_icon(page, favicon ? G_ICON(favicon) : NULL);
    gboolean muted = v && webkit_web_view_get_is_muted(v), sound = v && webkit_web_view_is_playing_audio(v);
    g_autoptr(GIcon) speaker = muted || sound ? g_themed_icon_new(muted ? "audio-volume-muted-symbolic" : "audio-volume-high-symbolic") : NULL;
    adw_tab_page_set_indicator_icon(page, speaker);
    adw_tab_page_set_indicator_activatable(page, speaker != NULL);
    if (tab == front(self))
        update_address(self);
}

static void on_selected(AdwTabView *v, GParamSpec *spec, BrowserWindow *self)
{
    g_object_set_data(G_OBJECT(self->entry), "edited", NULL);
    update_address(self);
    session_changed();
}

static void on_indicator(AdwTabView *v, AdwTabPage *page, BrowserWindow *self)
{
    WebKitWebView *w = browser_tab_view(BROWSER_TAB(adw_tab_page_get_child(page)));
    if (w)
        webkit_web_view_set_is_muted(w, !webkit_web_view_get_is_muted(w));
}

/* --- Tabs ----------------------------------------------------------------- */

static BrowserTab *on_open_tab(BrowserTab *from, WebKitWebView *related, gboolean select, BrowserWindow *self)
{
    return browser_window_add(self, browser_tab_new(self->private, related), select, TRUE);
}

static void on_tab_close(BrowserTab *tab, BrowserWindow *self) { adw_tab_view_close_page(self->tabs, adw_tab_view_get_page(self->tabs, GTK_WIDGET(tab))); }

static void on_tab_fullscreen(BrowserTab *tab, gboolean on, BrowserWindow *self)
{
    adw_toolbar_view_set_reveal_top_bars(ADW_TOOLBAR_VIEW(self->view), !on);
    if (on) gtk_window_fullscreen(GTK_WINDOW(self));
    else gtk_window_unfullscreen(GTK_WINDOW(self));
}

BrowserTab *browser_window_add(BrowserWindow *self, BrowserTab *tab, gboolean select, gboolean beside)
{
    AdwTabPage *current = adw_tab_view_get_selected_page(self->tabs);
    AdwTabPage *page = beside && current ? adw_tab_view_add_page(self->tabs, GTK_WIDGET(tab), current) : adw_tab_view_append(self->tabs, GTK_WIDGET(tab));
    g_signal_connect_object(tab, "changed", G_CALLBACK(on_tab_changed), self, 0);
    g_signal_connect_object(tab, "open-tab", G_CALLBACK(on_open_tab), self, 0);
    g_signal_connect_object(tab, "close", G_CALLBACK(on_tab_close), self, 0);
    g_signal_connect_object(tab, "fullscreen", G_CALLBACK(on_tab_fullscreen), self, 0);
    on_tab_changed(tab, self);
    if (select)
        adw_tab_view_set_selected_page(self->tabs, page);
    session_changed();
    return tab;
}

BrowserTab *browser_window_open(BrowserWindow *self, const char *uri, gboolean select)
{
    BrowserTab *tab = front(self);
    /* An untouched start page is used up instead of left behind. */
    if (!(uri && tab && browser_tab_is_start(tab)))
        tab = browser_window_add(self, browser_tab_new(self->private, NULL), select, FALSE);
    if (uri) {
        browser_tab_open(tab, uri);
        if (tab == front(self)) {
            WebKitWebView *view = browser_tab_view(tab);
            if (view)
                gtk_widget_grab_focus(GTK_WIDGET(view));
            else
                gtk_widget_grab_focus(self->entry);
        }
    } else {
        browser_tab_open(tab, "");
        gtk_widget_grab_focus(self->entry);
    }
    return tab;
}

void browser_window_go(BrowserWindow *self, const char *uri)
{
    BrowserTab *tab = front(self);
    if (tab) browser_tab_open(tab, uri);
    else browser_window_open(self, uri, TRUE);
}

static gboolean on_close_page(AdwTabView *v, AdwTabPage *page, BrowserWindow *self)
{
    BrowserTab *tab = BROWSER_TAB(adw_tab_page_get_child(page));
    if (!browser_tab_is_start(tab) && browser_tab_is_private(tab) == self->private)
        self->closed = g_slist_prepend(self->closed, g_strdup(browser_tab_uri(tab)));
    adw_tab_view_close_page_finish(v, page, TRUE);
    if (adw_tab_view_get_n_pages(v) == 0 && !self->closing)
        gtk_window_close(GTK_WINDOW(self));
    session_changed();
    return TRUE;
}

/* A tab pulled out of the window becomes a window. */
static AdwTabView *on_create_window(AdwTabView *v, BrowserWindow *self)
{
    BrowserWindow *w = browser_window_new(self->private);
    gtk_window_present(GTK_WINDOW(w));
    return w->tabs;
}

static void on_attached(AdwTabView *v, AdwTabPage *page, int at, BrowserWindow *self)
{
    GtkWidget *tab = adw_tab_page_get_child(page);
    if (g_signal_handler_find(tab, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_tab_changed, NULL) == 0) {
        /* Comes from another window. */
        if (g_object_get_data(G_OBJECT(tab), "moved")) {
            g_signal_connect_object(tab, "changed", G_CALLBACK(on_tab_changed), self, 0);
            g_signal_connect_object(tab, "open-tab", G_CALLBACK(on_open_tab), self, 0);
            g_signal_connect_object(tab, "close", G_CALLBACK(on_tab_close), self, 0);
            g_signal_connect_object(tab, "fullscreen", G_CALLBACK(on_tab_fullscreen), self, 0);
        }
    }
}

static void on_detached(AdwTabView *v, AdwTabPage *page, int at, BrowserWindow *self)
{
    GtkWidget *tab = adw_tab_page_get_child(page);
    g_signal_handlers_disconnect_by_data(tab, self);
    g_object_set_data(G_OBJECT(tab), "moved", GINT_TO_POINTER(1));
    if (adw_tab_view_get_n_pages(v) == 0 && !self->closing && adw_tab_view_get_is_transferring_page(v))
        gtk_window_close(GTK_WINDOW(self));
}

/* --- Address bar ----------------------------------------------------------- */

static void cancel_suggestions(BrowserWindow *self)
{
    self->suggest_generation++;
    if (self->suggest_cancel)
        g_cancellable_cancel(self->suggest_cancel);
    g_clear_object(&self->suggest_cancel);
}

static void hide_suggestions(BrowserWindow *self)
{
    cancel_suggestions(self);
    if (self->popover)
        gtk_popover_popdown(GTK_POPOVER(self->popover));
}

static void go(BrowserWindow *self, const char *uri)
{
    g_object_set_data(G_OBJECT(self->entry), "edited", NULL);
    hide_suggestions(self);
    browser_window_go(self, uri);
    BrowserTab *tab = front(self);
    WebKitWebView *view = tab ? browser_tab_view(tab) : NULL;
    if (view)
        gtk_widget_grab_focus(GTK_WIDGET(view));
}

static void on_activate(GtkEntry *e, BrowserWindow *self)
{
    GtkListBoxRow *row = gtk_widget_get_visible(self->popover) ? gtk_list_box_get_selected_row(GTK_LIST_BOX(self->list)) : NULL;
    const char *chosen = row ? g_object_get_data(G_OBJECT(row), "uri") : NULL;
    g_autofree char *uri = chosen ? g_strdup(chosen) : address_from_input(gtk_editable_get_text(GTK_EDITABLE(e)), browser_search_url());
    if (uri)
        go(self, uri);
}

static void on_suggestion(GtkListBox *box, GtkListBoxRow *row, BrowserWindow *self)
{
    g_autofree char *uri = g_strdup(g_object_get_data(G_OBJECT(row), "uri"));
    go(self, uri);
}

static void add_suggestion(BrowserWindow *self, const char *icon, const char *title, const char *sub, const char *uri)
{
    GtkWidget *row = gtk_list_box_row_new(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *a = gtk_label_new(title), *b = gtk_label_new(sub);
    gtk_label_set_ellipsize(GTK_LABEL(a), PANGO_ELLIPSIZE_END);
    gtk_label_set_ellipsize(GTK_LABEL(b), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(b), 0);
    gtk_widget_set_hexpand(b, TRUE);
    gtk_widget_add_css_class(b, "dim-label");
    gtk_box_append(GTK_BOX(line), gtk_image_new_from_icon_name(icon));
    gtk_box_append(GTK_BOX(line), a);
    gtk_box_append(GTK_BOX(line), b);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), line);
    g_autofree char *spoken = g_strconcat(title, ", ", sub, NULL);
    andesite_label(row, spoken);
    g_object_set_data_full(G_OBJECT(row), "uri", g_strdup(uri), g_free);
    g_object_set_data_full(G_OBJECT(row), "spoken", g_steal_pointer(&spoken), g_free);
    gtk_list_box_append(GTK_LIST_BOX(self->list), row);
}

static void show_suggestions(BrowserWindow *self, const char *text, GPtrArray *found)
{
    for (guint i = 0; i < found->len; i++) {
        Entry *s = found->pdata[i];
        g_autofree char *shown = address_for_display(s->uri);
        add_suggestion(self, store_is_bookmark(s->uri) ? "starred-symbolic" : "document-open-recent-symbolic", *s->title ? s->title : shown, *s->title ? shown : "", s->uri);
    }
    g_autofree char *search = address_from_input(text, browser_search_url());
    if (search && found->len)
        add_suggestion(self, "system-search-symbolic", text, g_str_has_prefix(search, "http") && !strchr(text, ' ') && strchr(text, '.') ? "Open" : "Search", search);
    if (!found->len) {
        gtk_popover_popdown(GTK_POPOVER(self->popover));
        return;
    }
    gtk_list_box_unselect_all(GTK_LIST_BOX(self->list));
    gtk_widget_set_size_request(self->list, MAX(gtk_widget_get_width(self->entry) - 20, 320), -1);
    gtk_popover_popup(GTK_POPOVER(self->popover));
}

typedef struct {
    GWeakRef window;
    GCancellable *cancel;
    char *text;
    guint generation;
} SuggestRequest;

static void on_suggestions(GObject *source, GAsyncResult *result, gpointer data)
{
    SuggestRequest *req = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) found = store_suggest_finish(result, &error);
    BrowserWindow *self = g_weak_ref_get(&req->window);
    if (self) {
        if (found && !self->closing && self->suggest_generation == req->generation &&
            g_str_equal(gtk_editable_get_text(GTK_EDITABLE(self->entry)), req->text) &&
            (gtk_widget_get_state_flags(self->entry) & GTK_STATE_FLAG_FOCUS_WITHIN) &&
            !(gtk_widget_get_visible(self->popover) && gtk_list_box_get_selected_row(GTK_LIST_BOX(self->list)))) {
            gtk_list_box_remove_all(GTK_LIST_BOX(self->list));
            show_suggestions(self, req->text, found);
        }
        g_object_unref(self);
    }
    g_weak_ref_clear(&req->window);
    g_clear_object(&req->cancel);
    g_free(req->text);
    g_free(req);
}

static void on_typed(GtkEditable *e, BrowserWindow *self)
{
    if (self->quiet)
        return;
    const char *text = gtk_editable_get_text(e);
    g_object_set_data(G_OBJECT(self->entry), "edited", GINT_TO_POINTER(1));
    if (!*text || !(gtk_widget_get_state_flags(self->entry) & GTK_STATE_FLAG_FOCUS_WITHIN)) {
        hide_suggestions(self);
        return;
    }
    cancel_suggestions(self);
    /* What was found before stays in view until the new answer is there, or the list would flicker with
     * every letter. Enter must not open a row chosen for the old text. */
    gtk_list_box_unselect_all(GTK_LIST_BOX(self->list));
    SuggestRequest *req = g_new0(SuggestRequest, 1);
    g_weak_ref_init(&req->window, self);
    req->cancel = g_cancellable_new();
    req->text = g_strdup(text);
    req->generation = self->suggest_generation;
    self->suggest_cancel = g_object_ref(req->cancel);
    store_suggest_async(text, 7, !self->private, req->cancel, on_suggestions, req);
}

static gboolean on_entry_key(GtkEventControllerKey *c, guint key, guint code, GdkModifierType mods, BrowserWindow *self)
{
    if (key == GDK_KEY_Escape) {
        g_object_set_data(G_OBJECT(self->entry), "edited", NULL);
        hide_suggestions(self);
        update_address(self);
        gtk_editable_select_region(GTK_EDITABLE(self->entry), 0, -1);
        return TRUE;
    }
    if ((key != GDK_KEY_Down && key != GDK_KEY_Up) || !gtk_widget_get_visible(self->popover))
        return FALSE;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(self->list));
    int at = row ? gtk_list_box_row_get_index(row) : -1;
    row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(self->list), key == GDK_KEY_Down ? at + 1 : MAX(at - 1, 0));
    if (row) {
        gtk_list_box_select_row(GTK_LIST_BOX(self->list), row);
        andesite_say(self->entry, g_object_get_data(G_OBJECT(row), "spoken")); /* the focus stays here */
    }
    return TRUE;
}

static gboolean select_all(gpointer entry)
{
    gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1);
    g_object_unref(entry);
    return G_SOURCE_REMOVE;
}

static void on_entry_focus(GtkEventControllerFocus *c, BrowserWindow *self) { g_idle_add(select_all, g_object_ref(self->entry)); }

static void on_entry_blur(GtkEventControllerFocus *c, BrowserWindow *self)
{
    hide_suggestions(self);
    g_object_set_data(G_OBJECT(self->entry), "edited", NULL);
    update_address(self);
}

/* --- Site information ------------------------------------------------------ */

static void on_blocking(AdwSwitchRow *row, GParamSpec *spec, BrowserWindow *self)
{
    gtk_popover_popdown(GTK_POPOVER(self->info));
    BrowserTab *tab = front(self);
    if (tab)
        browser_tab_set_blocking(tab, adw_switch_row_get_active(row));
}

static void on_permission_choice(AdwComboRow *row, GParamSpec *spec, char *origin)
{
    static const char *const values[] = { NULL, "allow", "block" };
    const char *key = g_object_get_data(G_OBJECT(row), "key");
    int selected = adw_combo_row_get_selected(row);
    if (selected < 0)
        return;
    if (g_str_equal(key, "screen")) {
        /* Screen sharing asks every time; only a refusal is remembered. */
        store_set_site(origin, key, selected == 1 ? "block" : NULL);
    } else if (selected < (int)G_N_ELEMENTS(values)) {
        store_set_site(origin, key, values[selected]);
    }
}

static void info_line(GtkWidget *group, const char *title, const char *value)
{
    GtkWidget *row = adw_action_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), value);
    adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), TRUE);
    gtk_widget_add_css_class(row, "property");
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}

/* "CN=Example CA,O=Example,C=US" -> "Example (Example CA)" */
static char *name_of(const char *dn)
{
    g_auto(GStrv) parts = g_strsplit(dn ? dn : "", ",", -1);
    const char *cn = NULL, *o = NULL;
    for (char **p = parts; *p; p++) {
        if (g_str_has_prefix(*p, "CN=")) cn = *p + 3;
        else if (g_str_has_prefix(*p, "O=")) o = *p + 2;
    }
    return cn && o ? g_strdup_printf("%s (%s)", o, cn) : g_strdup(cn ? cn : o ? o : dn ? dn : "");
}

static void free_origin(gpointer data, GClosure *closure) { g_free(data); }

static void show_info(BrowserWindow *self)
{
    static const struct { const char *key, *title; } permissions[] = { { "camera", "Camera" }, { "microphone", "Microphone" },
        { "location", "Location" }, { "notifications", "Notifications" }, { "clipboard", "Clipboard" }, { "screen", "Screen sharing" } };
    BrowserTab *tab = front(self);
    WebKitWebView *view = tab ? browser_tab_view(tab) : NULL;
    if (!tab || !view || browser_tab_is_start(tab))
        return;
    const char *uri = browser_tab_uri(tab);
    g_autofree char *origin = origin_of(uri), *site = address_for_display(origin ? origin : uri);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14), *scroll = gtk_scrolled_window_new(), *group = adw_preferences_group_new();
    gtk_widget_set_size_request(box, 350, -1);
    gtk_widget_set_margin_start(box, 8);
    gtk_widget_set_margin_end(box, 8);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);
    g_autofree char *safe = g_markup_escape_text(site, -1);
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), safe);
    GTlsCertificate *certificate = NULL;
    GTlsCertificateFlags flags = 0;
    if (webkit_web_view_get_tls_info(view, &certificate, &flags) && certificate) {
        g_autofree char *issuer = g_tls_certificate_get_issuer_name(certificate), *subject = g_tls_certificate_get_subject_name(certificate);
        g_autofree char *by = name_of(issuer), *to = name_of(subject);
        g_autoptr(GDateTime) until = g_tls_certificate_get_not_valid_after(certificate);
        g_autofree char *date = until ? g_date_time_format(until, "%-d %B %Y") : g_strdup("");
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), flags ? "Encrypted, but the certificate is not valid. You allowed it."
                                              : "The connection is encrypted. Others on the network cannot read or change it.");
        info_line(group, "Certificate for", to);
        info_line(group, "Vouched for by", by);
        info_line(group, "Valid until", date);
    } else {
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), g_str_has_prefix(uri, "file:") ? "A file on this computer."
            : "The connection is not encrypted. Others on the network can read and change it. Do not enter passwords.");
    }
    gtk_box_append(GTK_BOX(box), group);
    if (origin && !browser_tab_is_private(tab) && g_str_has_prefix(uri, "http")) {
        GtkWidget *site_group = adw_preferences_group_new(), *block = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(block), "Block ads and trackers");
        adw_switch_row_set_active(ADW_SWITCH_ROW(block), browser_tab_blocking(tab));
        gtk_widget_set_sensitive(block, pref_bool("block", TRUE));
        g_signal_connect(block, "notify::active", G_CALLBACK(on_blocking), self);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(site_group), block);
        for (gsize i = 0; i < G_N_ELEMENTS(permissions); i++) {
            static const char *const choices[] = { "Ask", "Allow", "Block", NULL };
            static const char *const screen_choices[] = { "Ask", "Block", NULL };
            gboolean screen = g_str_equal(permissions[i].key, "screen");
            GtkWidget *row = adw_combo_row_new();
            g_autoptr(GtkStringList) model = gtk_string_list_new(screen ? screen_choices : choices);
            g_autofree char *value = store_site(origin, permissions[i].key);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), permissions[i].title);
            adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
            adw_combo_row_set_selected(ADW_COMBO_ROW(row), screen
                ? (g_str_equal(value, "block") ? 1 : 0)
                : g_str_equal(value, "allow") ? 1 : g_str_equal(value, "block") ? 2 : 0);
            g_object_set_data(G_OBJECT(row), "key", (gpointer)permissions[i].key);
            g_signal_connect_data(row, "notify::selected", G_CALLBACK(on_permission_choice), g_strdup(origin), free_origin, 0);
            adw_preferences_group_add(ADW_PREFERENCES_GROUP(site_group), row);
        }
        gtk_box_append(GTK_BOX(box), site_group);
    }
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 520);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), box);
    gtk_popover_set_child(GTK_POPOVER(self->info), scroll);
    GdkRectangle area;
    gtk_entry_get_icon_area(GTK_ENTRY(self->entry), GTK_ENTRY_ICON_PRIMARY, &area);
    gtk_popover_set_pointing_to(GTK_POPOVER(self->info), &area);
    gtk_popover_popup(GTK_POPOVER(self->info));
}

static void on_icon(GtkEntry *e, GtkEntryIconPosition where, BrowserWindow *self) { if (where == GTK_ENTRY_ICON_PRIMARY) show_info(self); }

/* --- Actions --------------------------------------------------------------- */

static void set_zoom(BrowserWindow *self, double level)
{
    BrowserTab *tab = front(self);
    WebKitWebView *view = tab ? browser_tab_view(tab) : NULL;
    if (!tab || !view || browser_tab_is_start(tab))
        return;
    level = CLAMP(level, 0.3, 5);
    webkit_web_view_set_zoom_level(view, level);
    if (!browser_tab_is_private(tab)) {
        char text[G_ASCII_DTOSTR_BUF_SIZE];
        g_autofree char *origin = origin_of(browser_tab_uri(tab));
        g_ascii_formatd(text, sizeof text, "%.2f", level);
        store_set_site(origin, "zoom", ABS(level - 1) < 0.01 ? NULL : text);
    }
    update_address(self);
}

static double zoom_step(double now, int direction)
{
    static const double steps[] = { 0.3, 0.5, 0.67, 0.8, 0.9, 1, 1.1, 1.25, 1.5, 1.75, 2, 2.5, 3, 4, 5 };
    if (direction > 0) {
        for (gsize i = 0; i < G_N_ELEMENTS(steps); i++)
            if (steps[i] > now + 0.01)
                return steps[i];
        return 5;
    }
    for (int i = G_N_ELEMENTS(steps) - 1; i >= 0; i--)
        if (steps[i] < now - 0.01)
            return steps[i];
    return 0.3;
}

static void on_action(GSimpleAction *action, GVariant *param, gpointer data)
{
    BrowserWindow *self = data;
    const char *name = g_action_get_name(G_ACTION(action));
    BrowserTab *tab = front(self);
    WebKitWebView *v = tab ? browser_tab_view(tab) : NULL;
    if (g_str_equal(name, "new-tab")) browser_window_open(self, NULL, TRUE);
    else if (g_str_equal(name, "address")) {
        gtk_widget_grab_focus(self->entry);
        gtk_editable_select_region(GTK_EDITABLE(self->entry), 0, -1);
    }
    else if (g_str_equal(name, "reopen") && self->closed) {
        g_autofree char *uri = self->closed->data;
        self->closed = g_slist_delete_link(self->closed, self->closed);
        browser_window_open(self, uri, TRUE);
    } else if (g_str_equal(name, "history")) library_show(self, "history");
    else if (g_str_equal(name, "bookmarks")) library_show(self, "bookmarks");
    else if (g_str_equal(name, "preferences")) prefs_show(self);
    else if (g_str_equal(name, "fullscreen")) g_object_set(self, "fullscreened", !gtk_window_is_fullscreen(GTK_WINDOW(self)), NULL);
    else if (g_str_equal(name, "tab")) {
        int n = g_variant_get_int32(param), count = adw_tab_view_get_n_pages(self->tabs);
        if (n <= count || n == 9)
            adw_tab_view_set_selected_page(self->tabs, adw_tab_view_get_nth_page(self->tabs, n == 9 ? count - 1 : n - 1));
    } else if (!tab) return;
    else if (g_str_equal(name, "close-tab")) adw_tab_view_close_page(self->tabs, adw_tab_view_get_selected_page(self->tabs));
    else if (g_str_equal(name, "back")) { if (v) webkit_web_view_go_back(v); }
    else if (g_str_equal(name, "forward")) { if (v) webkit_web_view_go_forward(v); }
    else if (g_str_equal(name, "reload")) {
        if (!v) {
            g_autofree char *uri = g_strdup(browser_tab_uri(tab));
            if (*uri) browser_tab_open(tab, uri);
        } else if (webkit_web_view_is_loading(v)) webkit_web_view_stop_loading(v);
        else if (webkit_web_view_get_uri(v) && g_str_equal(webkit_web_view_get_uri(v), browser_tab_uri(tab))) webkit_web_view_reload(v);
        else {
            g_autofree char *uri = g_strdup(browser_tab_uri(tab));
            browser_tab_open(tab, uri);
        }
    } else if (g_str_equal(name, "reload-all")) {
        for (int i = 0; i < adw_tab_view_get_n_pages(self->tabs); i++) {
            AdwTabPage *page = adw_tab_view_get_nth_page(self->tabs, i);
            BrowserTab *other = BROWSER_TAB(adw_tab_page_get_child(page));
            WebKitWebView *view = browser_tab_view(other);
            if (view && !browser_tab_is_start(other))
                webkit_web_view_reload_bypass_cache(view);
        }
    } else if (g_str_equal(name, "bookmark")) {
        const char *uri = browser_tab_uri(tab);
        if (g_str_has_prefix(uri, "http")) {
            gboolean on = !store_is_bookmark(uri);
            g_autofree char *title = browser_tab_title(tab);
            store_set_bookmark(uri, title, on);
            update_address(self);
            andesite_toast(GTK_WIDGET(tab), on ? "Bookmark added" : "Bookmark removed");
        }
    } else if (g_str_equal(name, "find")) browser_tab_show_find(tab);
    else if (g_str_equal(name, "zoom-in")) set_zoom(self, zoom_step(v ? webkit_web_view_get_zoom_level(v) : 1, 1));
    else if (g_str_equal(name, "zoom-out")) set_zoom(self, zoom_step(v ? webkit_web_view_get_zoom_level(v) : 1, -1));
    else if (g_str_equal(name, "zoom-reset")) set_zoom(self, 1);
    else if (g_str_equal(name, "print") && v) {
        g_autoptr(WebKitPrintOperation) p = webkit_print_operation_new(v);
        webkit_print_operation_run_dialog(p, GTK_WINDOW(self));
    } else if (g_str_equal(name, "inspect") && v) webkit_web_inspector_show(webkit_web_view_get_inspector(v));
}

static gboolean on_window_close(GtkWindow *w, gpointer data)
{
    BrowserWindow *self = BROWSER_WINDOW(w);
    session_flush();
    self->closing = TRUE;
    if (self->suggest_cancel)
        g_cancellable_cancel(self->suggest_cancel);
    return FALSE;
}

/* --- Object --------------------------------------------------------------- */

static void browser_window_dispose(GObject *object)
{
    BrowserWindow *self = BROWSER_WINDOW(object);
    self->closing = TRUE;
    if (self->suggest_cancel) {
        g_cancellable_cancel(self->suggest_cancel);
        g_clear_object(&self->suggest_cancel);
    }
    g_clear_pointer(&self->popover, gtk_widget_unparent);
    g_clear_pointer(&self->info, gtk_widget_unparent);
    g_slist_free_full(g_steal_pointer(&self->closed), g_free);
    G_OBJECT_CLASS(browser_window_parent_class)->dispose(object);
}

static void browser_window_class_init(BrowserWindowClass *class) { G_OBJECT_CLASS(class)->dispose = browser_window_dispose; }

static GtkWidget *button(const char *icon, const char *tip, const char *action)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_set_tooltip_text(b, tip);
    gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
    return b;
}

static GMenuModel *menu(void)
{
    static const char *const sections[][5][2] = {
        { { "New tab", "win.new-tab" }, { "New window", "app.new-window" }, { "New private window", "app.private" } },
        { { "Bookmarks", "win.bookmarks" }, { "History", "win.history" }, { "Reopen closed tab", "win.reopen" } },
        { { "Find on page…", "win.find" }, { "Zoom in", "win.zoom-in" }, { "Zoom out", "win.zoom-out" }, { "Print…", "win.print" }, { "Full screen", "win.fullscreen" } },
        { { "Settings", "win.preferences" }, { "About", "app.about" } } };
    GMenu *m = g_menu_new();
    for (gsize s = 0; s < G_N_ELEMENTS(sections); s++) {
        g_autoptr(GMenu) part = g_menu_new();
        for (int i = 0; i < 5 && sections[s][i][0]; i++)
            g_menu_append(part, sections[s][i][0], sections[s][i][1]);
        g_menu_append_section(m, NULL, G_MENU_MODEL(part));
    }
    return G_MENU_MODEL(m);
}

static void browser_window_init(BrowserWindow *self)
{
    static const char *const names[] = { "new-tab", "address", "reopen", "history", "bookmarks", "preferences", "fullscreen", "close-tab", "back", "forward", "reload",
        "reload-all", "bookmark", "find", "zoom-in", "zoom-out", "zoom-reset", "print", "inspect" };
    for (gsize i = 0; i < G_N_ELEMENTS(names); i++) {
        g_autoptr(GSimpleAction) a = g_simple_action_new(names[i], NULL);
        g_signal_connect(a, "activate", G_CALLBACK(on_action), self);
        g_action_map_add_action(G_ACTION_MAP(self), G_ACTION(a));
    }
    g_autoptr(GSimpleAction) nth = g_simple_action_new("tab", G_VARIANT_TYPE_INT32);
    g_signal_connect(nth, "activate", G_CALLBACK(on_action), self);
    g_action_map_add_action(G_ACTION_MAP(self), G_ACTION(nth));

    self->tabs = ADW_TAB_VIEW(adw_tab_view_new());
    GtkWidget *bar = adw_header_bar_new(), *strip = GTK_WIDGET(adw_tab_bar_new()), *clamp = adw_clamp_new();
    self->back = button("go-previous-symbolic", "Back", "win.back");
    self->forward = button("go-next-symbolic", "Forward", "win.forward");
    self->reload = button("view-refresh-symbolic", "Reload", "win.reload");
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), self->back);
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), self->forward);
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), self->reload);

    self->entry = gtk_entry_new();
    gtk_widget_add_css_class(self->entry, "address");
    gtk_entry_set_placeholder_text(GTK_ENTRY(self->entry), "Search or enter an address");
    andesite_label(self->entry, "Address or search");
    gtk_entry_set_input_purpose(GTK_ENTRY(self->entry), GTK_INPUT_PURPOSE_URL);
    gtk_widget_set_hexpand(self->entry, TRUE);
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 760);
    adw_clamp_set_child(ADW_CLAMP(clamp), self->entry);
    gtk_widget_set_hexpand(clamp, TRUE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(bar), clamp);
    adw_header_bar_set_centering_policy(ADW_HEADER_BAR(bar), ADW_CENTERING_POLICY_LOOSE);
    g_signal_connect(self->entry, "activate", G_CALLBACK(on_activate), self);
    g_signal_connect(self->entry, "changed", G_CALLBACK(on_typed), self);
    g_signal_connect(self->entry, "icon-press", G_CALLBACK(on_icon), self);
    GtkEventController *key = gtk_event_controller_key_new(), *focus = gtk_event_controller_focus_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_entry_key), self);
    g_signal_connect(focus, "enter", G_CALLBACK(on_entry_focus), self);
    g_signal_connect(focus, "leave", G_CALLBACK(on_entry_blur), self);
    gtk_widget_add_controller(self->entry, key);
    gtk_widget_add_controller(self->entry, focus);

    self->popover = gtk_popover_new();
    gtk_popover_set_autohide(GTK_POPOVER(self->popover), FALSE);
    gtk_popover_set_has_arrow(GTK_POPOVER(self->popover), FALSE);
    self->list = gtk_list_box_new();
    gtk_widget_add_css_class(self->list, "suggestions");
    gtk_widget_set_focusable(self->list, FALSE);
    gtk_popover_set_child(GTK_POPOVER(self->popover), self->list);
    gtk_widget_set_parent(self->popover, self->entry);
    g_signal_connect(self->list, "row-activated", G_CALLBACK(on_suggestion), self);
    self->info = gtk_popover_new();
    gtk_widget_set_parent(self->info, self->entry);

    GtkWidget *more = gtk_menu_button_new();
    g_autoptr(GMenuModel) model = menu();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(more), "open-menu-symbolic");
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(more), model);
    gtk_menu_button_set_primary(GTK_MENU_BUTTON(more), TRUE);
    gtk_widget_set_tooltip_text(more, "Menu");
    self->star = button("non-starred-symbolic", "Add bookmark", "win.bookmark");
    self->zoom = gtk_button_new();
    gtk_actionable_set_action_name(GTK_ACTIONABLE(self->zoom), "win.zoom-reset");
    gtk_widget_set_tooltip_text(self->zoom, "Back to 100%");
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), more);
    self->downloads = gtk_menu_button_new();
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), self->downloads);
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), button("tab-new-symbolic", "New tab", "win.new-tab"));
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), self->star);
    adw_header_bar_pack_end(ADW_HEADER_BAR(bar), self->zoom);

    adw_tab_bar_set_view(ADW_TAB_BAR(strip), self->tabs);
    self->view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(self->view), bar);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(self->view), strip);
    GtkWidget *toasts = adw_toast_overlay_new();
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), GTK_WIDGET(self->tabs));
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(self->view), toasts);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(self), self->view);
    gtk_window_set_default_size(GTK_WINDOW(self), 1180, 780);
    gtk_window_set_icon_name(GTK_WINDOW(self), "org.andesite.Browser");

    g_signal_connect(self->tabs, "notify::selected-page", G_CALLBACK(on_selected), self);
    g_signal_connect(self->tabs, "close-page", G_CALLBACK(on_close_page), self);
    g_signal_connect(self->tabs, "indicator-activated", G_CALLBACK(on_indicator), self);
    g_signal_connect(self->tabs, "create-window", G_CALLBACK(on_create_window), self);
    g_signal_connect(self->tabs, "page-attached", G_CALLBACK(on_attached), self);
    g_signal_connect(self->tabs, "page-detached", G_CALLBACK(on_detached), self);
    g_signal_connect(self, "close-request", G_CALLBACK(on_window_close), NULL);
}

BrowserWindow *browser_window_new(gboolean private)
{
    BrowserWindow *self = g_object_new(BROWSER_TYPE_WINDOW, "application", browser_app(), NULL);
    self->private = private;
    downloads_bind(GTK_MENU_BUTTON(self->downloads), browser_session(private));
    if (private)
        gtk_widget_add_css_class(GTK_WIDGET(self), "private");
    return self;
}
