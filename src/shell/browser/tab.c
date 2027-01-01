/* One tab: the page, what stands in for it (start page, errors), find bar, permission bar. */
#include "browser.h"

struct _BrowserTab {
    GtkBox parent;
    gboolean private, blocking, filtered, upgraded, pending;
    WebKitWebView *view;
    WebKitUserContentManager *content;
    char *uri;                       /* asked for; "" on the start page */
    char *visited;                   /* last address put into the history */
    char *failed_host, *failed_message;
    gboolean failed_network;
    GtkWidget *stack, *start, *start_grid, *start_recent, *problem, *problem_buttons, *load, *hint;
    GtkWidget *find_bar, *find_entry, *find_count;
    GtkWidget *ask_bar, *ask_label;
    GQueue asks;                     /* Ask */
    GTlsCertificate *bad_certificate;
    char *bad_host;
    GCancellable *external_cancel;
};
G_DEFINE_FINAL_TYPE(BrowserTab, browser_tab, GTK_TYPE_BOX)

enum { CHANGED, OPEN_TAB, CLOSE, FULLSCREEN, N_SIGNALS };
static guint signals[N_SIGNALS];

typedef struct { WebKitPermissionRequest *request; char *origin, *keys[3], *text; } Ask;

static void changed(BrowserTab *self) { g_signal_emit(self, signals[CHANGED], 0); }

WebKitWebView *browser_tab_view(BrowserTab *self) { return self->view; }
gboolean browser_tab_is_private(BrowserTab *self) { return self->private; }
const char *browser_tab_uri(BrowserTab *self) { return self->uri; }
gboolean browser_tab_is_start(BrowserTab *self) { return !*self->uri; }
gboolean browser_tab_has_problem(BrowserTab *self) { return g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(self->stack)), "problem") == 0; }
gboolean browser_tab_blocking(BrowserTab *self) { return self->blocking; }

char *browser_tab_title(BrowserTab *self)
{
    if (!*self->uri)
        return g_strdup(self->private ? "Private tab" : "New tab");
    const char *title = self->view ? webkit_web_view_get_title(self->view) : NULL;
    return title && *title && !browser_tab_has_problem(self) ? g_strdup(title) : address_for_display(self->uri);
}

/* --- Content blocking ----------------------------------------------------- */

static void apply_blocking(BrowserTab *self)
{
    WebKitUserContentFilter *filter = browser_filter();
    g_autofree char *origin = origin_of(self->uri), *choice = store_site(origin, "block");
    self->blocking = pref_bool("block", TRUE) && !g_str_equal(choice, "off");
    if (!filter || self->blocking == self->filtered)
        return;
    if (self->blocking) webkit_user_content_manager_add_filter(self->content, filter);
    else webkit_user_content_manager_remove_filter(self->content, filter);
    self->filtered = self->blocking;
}

void browser_tab_set_blocking(BrowserTab *self, gboolean on)
{
    g_autofree char *origin = origin_of(self->uri);
    store_set_site(origin, "block", on ? NULL : "off");
    apply_blocking(self);
    if (self->view) webkit_web_view_reload(self->view);
    changed(self);
}

void browser_tab_refresh_filter(BrowserTab *self) { apply_blocking(self); }

/* --- Start page ----------------------------------------------------------- */

static void on_site(GtkButton *b, BrowserTab *self) { browser_tab_open(self, g_object_get_data(G_OBJECT(b), "uri")); }

static void fill_start(BrowserTab *self)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(self->start_grid)))
        gtk_flow_box_remove(GTK_FLOW_BOX(self->start_grid), c);
    g_autoptr(GPtrArray) sites = store_bookmarks("");
    if (sites->len > 12)
        g_ptr_array_set_size(sites, 12);
    if (!self->private) {
        g_autoptr(GPtrArray) top = store_top(12);
        for (guint i = 0; i < top->len && sites->len < 12; i++) {
            Entry *e = top->pdata[i];
            if (!store_is_bookmark(e->uri)) {
                Entry *copy = g_new0(Entry, 1);
                copy->uri = g_strdup(e->uri);
                copy->title = g_strdup(e->title);
                g_ptr_array_add(sites, copy);
            }
        }
    }
    for (guint i = 0; i < sites->len; i++) {
        Entry *e = sites->pdata[i];
        g_autofree char *shown = address_for_display(e->uri);
        const char *name = *e->title ? e->title : shown;
        GtkWidget *button = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *label = gtk_label_new(name);
        /* A letter on a colour from the name: page icons would tell sites nothing, but are not always there. */
        GtkWidget *face = adw_avatar_new(48, g_str_has_prefix(shown, "www.") ? shown + 4 : shown, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 13);
        gtk_box_append(GTK_BOX(box), face);
        gtk_box_append(GTK_BOX(box), label);
        gtk_button_set_child(GTK_BUTTON(button), box);
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_add_css_class(button, "start-site");
        gtk_widget_set_tooltip_text(button, shown);
        g_object_set_data_full(G_OBJECT(button), "uri", g_strdup(e->uri), g_free);
        g_signal_connect(button, "clicked", G_CALLBACK(on_site), self);
        gtk_flow_box_append(GTK_FLOW_BOX(self->start_grid), button);
    }
    gtk_widget_set_visible(self->start_grid, sites->len > 0);
}

static GtkWidget *start_page(BrowserTab *self);

static void ensure_start(BrowserTab *self)
{
    if (!self->start) {
        self->start = start_page(self);
        gtk_stack_add_named(GTK_STACK(self->stack), self->start, "start");
    }
}

static GtkWidget *start_page(BrowserTab *self)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 26), *clamp = adw_clamp_new(), *scroll = gtk_scrolled_window_new();
    GtkWidget *title = gtk_label_new(self->private ? "Private browsing" : "Where to?");
    gtk_widget_add_css_class(title, "andesite-hero");
    gtk_box_append(GTK_BOX(box), title);
    GtkWidget *text = gtk_label_new(self->private
        ? "Private tabs stay out of history. Closing the last private window clears its cookies and download list. Files and bookmarks stay. Your network and the sites can still see you."
        : "Type an address or a search above.");
    gtk_label_set_wrap(GTK_LABEL(text), TRUE);
    gtk_label_set_justify(GTK_LABEL(text), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars(GTK_LABEL(text), 60);
    gtk_widget_add_css_class(text, "andesite-lead");
    gtk_box_append(GTK_BOX(box), text);
    self->start_grid = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(self->start_grid), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(self->start_grid), 6);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(self->start_grid), TRUE);
    gtk_box_append(GTK_BOX(box), self->start_grid);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(box, 36);
    gtk_widget_set_margin_bottom(box, 60);
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 860);
    adw_clamp_set_child(ADW_CLAMP(clamp), box);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), clamp);
    return scroll;
}

/* --- Errors: drawn by us, not by a page, so that no site can imitate them ---- */

static void clear_problem(BrowserTab *self)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(self->problem_buttons)))
        gtk_box_remove(GTK_BOX(self->problem_buttons), c);
}

static GtkWidget *problem(BrowserTab *self, const char *icon, const char *title, const char *text)
{
    self->failed_network = FALSE;
    if (!self->problem) {
        self->problem = adw_status_page_new();
        self->problem_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        gtk_widget_set_halign(self->problem_buttons, GTK_ALIGN_CENTER);
        adw_status_page_set_child(ADW_STATUS_PAGE(self->problem), self->problem_buttons);
        gtk_stack_add_named(GTK_STACK(self->stack), self->problem, "problem");
    }
    clear_problem(self);
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(self->problem), icon);
    adw_status_page_set_title(ADW_STATUS_PAGE(self->problem), title);
    g_autofree char *safe = g_markup_escape_text(text, -1);
    adw_status_page_set_description(ADW_STATUS_PAGE(self->problem), safe);
    gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "problem");
    changed(self);
    return self->problem_buttons;
}

static void add_button(BrowserTab *self, const char *label, const char *class, GCallback fn)
{
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "pill");
    if (class)
        gtk_widget_add_css_class(b, class);
    g_signal_connect(b, "clicked", fn, self);
    gtk_box_append(GTK_BOX(self->problem_buttons), b);
}

static void on_retry(GtkButton *b, BrowserTab *self)
{
    g_autofree char *uri = g_strdup(self->uri);
    browser_tab_open(self, uri);
}

static void on_plain(GtkButton *b, BrowserTab *self)
{
    if (g_str_has_prefix(self->uri, "https://")) {
        g_autofree char *uri = g_strconcat("http://", self->uri + 8, NULL);
        browser_tab_open(self, uri);
        self->upgraded = FALSE;
    }
}

static void on_back_to_safety(GtkButton *b, BrowserTab *self)
{
    if (webkit_web_view_can_go_back(self->view)) webkit_web_view_go_back(self->view);
    else browser_tab_open(self, "");
}

static void on_risk(GtkButton *b, BrowserTab *self)
{
    if (!self->bad_certificate)
        return;
    webkit_network_session_allow_tls_certificate_for_host(webkit_web_view_get_network_session(self->view), self->bad_certificate, self->bad_host);
    on_retry(b, self);
}

static void update_network_error(gpointer data)
{
    BrowserTab *self = data;
    if (!self->failed_network || !browser_tab_has_problem(self))
        return;
    g_autofree char *net = andesite_get_string("Network", "State", "online");
    gboolean offline = g_str_equal(net, "offline") && andesite_system_available();
    g_autofree char *title = offline ? g_strdup("You are not connected") : g_strdup_printf("%s cannot be reached", self->failed_host);
    g_autofree char *text = offline ? g_strdup("Connect to a network, then try again.") : g_strdup(self->failed_message);
    g_autofree char *safe = g_markup_escape_text(text, -1);
    adw_status_page_set_title(ADW_STATUS_PAGE(self->problem), title);
    adw_status_page_set_description(ADW_STATUS_PAGE(self->problem), safe);
}

static gboolean on_failed(WebKitWebView *v, WebKitLoadEvent event, const char *uri, GError *error, BrowserTab *self)
{
    if (g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) ||
        g_error_matches(error, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE))
        return TRUE;
    g_autoptr(GUri) u = g_uri_parse(uri, G_URI_FLAGS_NON_DNS, NULL);
    const char *host = u && g_uri_get_host(u) ? g_uri_get_host(u) : "this address";
    g_autofree char *net = andesite_get_string("Network", "State", "online"), *title = NULL, *text = NULL;
    g_set_str(&self->uri, uri);
    g_set_str(&self->failed_host, host);
    g_set_str(&self->failed_message, error->message);
    if (g_str_equal(net, "offline") && andesite_system_available()) {
        title = g_strdup("You are not connected");
        text = g_strdup("Connect to a network, then try again.");
    } else if (g_error_matches(error, G_RESOLVER_ERROR, G_RESOLVER_ERROR_NOT_FOUND) || g_error_matches(error, G_RESOLVER_ERROR, G_RESOLVER_ERROR_TEMPORARY_FAILURE)) {
        title = g_strdup_printf("%s was not found", host);
        text = g_strdup("Check the address for typing mistakes.");
    } else {
        title = g_strdup_printf("%s cannot be reached", host);
        text = g_strdup(error->message);
    }
    problem(self, "network-error-symbolic", title, text);
    add_button(self, "Try again", "suggested-action", G_CALLBACK(on_retry));
    if (self->upgraded && g_str_has_prefix(uri, "https://"))
        add_button(self, "Try without encryption", NULL, G_CALLBACK(on_plain));
    self->failed_network = TRUE;
    andesite_when_ready("Network", self, update_network_error, self, NULL);
    return TRUE;
}

static char *certificate_problem(GTlsCertificateFlags flags, const char *host)
{
    if (flags & G_TLS_CERTIFICATE_EXPIRED) return g_strdup("Its certificate has expired. The site's owner may have forgotten to renew it, or this computer's clock is wrong.");
    if (flags & G_TLS_CERTIFICATE_NOT_ACTIVATED) return g_strdup("Its certificate is not valid yet. This computer's clock may be wrong.");
    if (flags & G_TLS_CERTIFICATE_BAD_IDENTITY) return g_strdup_printf("The certificate belongs to another site, not to %s.", host);
    if (flags & G_TLS_CERTIFICATE_REVOKED) return g_strdup("Its certificate has been withdrawn.");
    if (flags & G_TLS_CERTIFICATE_UNKNOWN_CA) return g_strdup("Nobody this computer trusts has vouched for its certificate.");
    return g_strdup("Its certificate is not valid.");
}

static gboolean on_tls_failed(WebKitWebView *v, const char *uri, GTlsCertificate *certificate, GTlsCertificateFlags flags, BrowserTab *self)
{
    g_autoptr(GUri) u = g_uri_parse(uri, G_URI_FLAGS_NON_DNS, NULL);
    const char *host = u && g_uri_get_host(u) ? g_uri_get_host(u) : "";
    g_autofree char *why = certificate_problem(flags, host);
    g_autofree char *title = g_strdup_printf("%s cannot prove who it is", host);
    g_autofree char *text = g_strconcat(why, "\nSomebody could be reading or changing what you send. Do not enter passwords or card numbers.", NULL);
    g_set_str(&self->uri, uri);
    g_set_object(&self->bad_certificate, certificate);
    g_set_str(&self->bad_host, host);
    problem(self, "channel-insecure-symbolic", title, text);
    add_button(self, "Go back", "suggested-action", G_CALLBACK(on_back_to_safety));
    add_button(self, "Open anyway", "destructive-action", G_CALLBACK(on_risk));
    return TRUE;
}

static void on_terminated(WebKitWebView *v, WebKitWebProcessTerminationReason reason, BrowserTab *self)
{
    if (reason == WEBKIT_WEB_PROCESS_TERMINATED_BY_API)
        return;
    problem(self, "computer-fail-symbolic", "This page stopped working",
            reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT ? "It needed more memory than there is. Other tabs are not affected." : "Other tabs are not affected.");
    add_button(self, "Load again", "suggested-action", G_CALLBACK(on_retry));
}

/* --- Permissions ---------------------------------------------------------- */

static void ask_free(Ask *a)
{
    g_object_unref(a->request);
    g_free(a->origin);
    for (int i = 0; a->keys[i]; i++)
        g_free(a->keys[i]);
    g_free(a->text);
    g_free(a);
}

static void ensure_ask(BrowserTab *self);

static void show_ask(BrowserTab *self)
{
    if (!self->ask_bar) {
        if (g_queue_is_empty(&self->asks))
            return;
        ensure_ask(self);
    }
    Ask *a = g_queue_peek_head(&self->asks);
    if (a)
        gtk_label_set_text(GTK_LABEL(self->ask_label), a->text);
    gtk_revealer_set_reveal_child(GTK_REVEALER(self->ask_bar), a != NULL);
}

static void answer(BrowserTab *self, gboolean allow, gboolean remember)
{
    Ask *a = g_queue_pop_head(&self->asks);
    if (!a)
        return;
    if (allow) webkit_permission_request_allow(a->request);
    else webkit_permission_request_deny(a->request);
    if (remember && !self->private) {
        for (int i = 0; a->keys[i]; i++) {
            if (g_str_equal(a->keys[i], "screen"))
                store_set_site(a->origin, a->keys[i], allow ? NULL : "block");
            else
                store_set_site(a->origin, a->keys[i], allow ? "allow" : "block");
        }
    }
    ask_free(a);
    show_ask(self);
}

static void on_allow(GtkButton *b, BrowserTab *self) { answer(self, TRUE, TRUE); }
static void on_block(GtkButton *b, BrowserTab *self) { answer(self, FALSE, TRUE); }

static void ensure_ask(BrowserTab *self)
{
    if (self->ask_bar)
        return;
    /* Permission bar */
    self->ask_bar = gtk_revealer_new();
    GtkWidget *ask = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *block = gtk_button_new_with_label("Block"), *allow = gtk_button_new_with_label("Allow");
    gtk_widget_add_css_class(ask, "ask");
    self->ask_label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(self->ask_label), 0);
    gtk_label_set_wrap(GTK_LABEL(self->ask_label), TRUE);
    gtk_widget_set_hexpand(self->ask_label, TRUE);
    gtk_box_append(GTK_BOX(ask), self->ask_label);
    gtk_box_append(GTK_BOX(ask), block);
    gtk_box_append(GTK_BOX(ask), allow);
    g_signal_connect(block, "clicked", G_CALLBACK(on_block), self);
    g_signal_connect(allow, "clicked", G_CALLBACK(on_allow), self);
    gtk_revealer_set_child(GTK_REVEALER(self->ask_bar), ask);
    gtk_box_append(GTK_BOX(self), self->ask_bar);
}

static gboolean on_permission(WebKitWebView *v, WebKitPermissionRequest *request, BrowserTab *self)
{
    const char *keys[3] = { NULL, NULL, NULL }, *what = NULL;
    if (WEBKIT_IS_GEOLOCATION_PERMISSION_REQUEST(request)) {
        keys[0] = "location"; what = "know where you are";
    } else if (WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(request)) {
        keys[0] = "notifications"; what = "show notifications";
    } else if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(request)) {
        gboolean camera = webkit_user_media_permission_is_for_video_device(WEBKIT_USER_MEDIA_PERMISSION_REQUEST(request));
        gboolean sound = webkit_user_media_permission_is_for_audio_device(WEBKIT_USER_MEDIA_PERMISSION_REQUEST(request));
        gboolean display = webkit_user_media_permission_is_for_display_device(WEBKIT_USER_MEDIA_PERMISSION_REQUEST(request));
        if (display) {
            keys[0] = "screen"; what = "see your screen";
        } else if (camera || sound) {
            int n = 0;
            if (camera) keys[n++] = "camera";
            if (sound) keys[n++] = "microphone";
            what = camera && sound ? "use your camera and microphone" : camera ? "use your camera" : "use your microphone";
        } else {
            webkit_permission_request_deny(request);
            return TRUE;
        }
    } else if (WEBKIT_IS_POINTER_LOCK_PERMISSION_REQUEST(request)) {
        webkit_permission_request_allow(request); /* Esc ends it */
        return TRUE;
    } else if (WEBKIT_IS_CLIPBOARD_PERMISSION_REQUEST(request)) {
        keys[0] = "clipboard"; what = "read what you copied";
    } else {
        webkit_permission_request_deny(request);
        return TRUE;
    }
    char *origin = origin_of(webkit_web_view_get_uri(v));
    SiteDecision decision = store_site_decision(origin, keys);
    if (!origin || decision == SITE_BLOCK || g_queue_get_length(&self->asks) >= 6) {
        webkit_permission_request_deny(request);
        g_free(origin);
        return TRUE;
    }
    if (!self->private && decision == SITE_ALLOW) {
        webkit_permission_request_allow(request);
        g_free(origin);
        return TRUE;
    }
    g_autofree char *site = address_for_display(origin);
    Ask *a = g_new0(Ask, 1);
    a->request = g_object_ref(request);
    a->origin = origin;
    for (int i = 0; keys[i]; i++)
        a->keys[i] = g_strdup(keys[i]);
    a->text = g_strdup_printf("%s wants to %s.", site, what);
    g_queue_push_tail(&self->asks, a);
    show_ask(self);
    return TRUE;
}

/* A page that is left takes its questions with it. */
static void drop_asks(BrowserTab *self)
{
    while (!g_queue_is_empty(&self->asks))
        answer(self, FALSE, FALSE);
}

/* --- Navigation ----------------------------------------------------------- */

static void ensure_view(BrowserTab *self, WebKitWebView *related);

static void load_now(BrowserTab *self)
{
    if (!self->view)
        ensure_view(self, NULL);
    apply_blocking(self);
    gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "web");
    self->pending = FALSE;
    if (*self->uri)
        webkit_web_view_load_uri(self->view, self->uri);
    changed(self);
}

/* A hidden or restored tab does not start WebKit until somebody looks at it. */
static void on_map(GtkWidget *w, BrowserTab *self)
{
    if (self->pending || (!self->view && *self->uri))
        load_now(self);
}

void browser_tab_open(BrowserTab *self, const char *uri)
{
    self->failed_network = FALSE;
    if (self->view)
        webkit_web_view_stop_loading(self->view);
    drop_asks(self);
    if (!uri || !*uri) {
        g_set_str(&self->uri, "");
        self->pending = FALSE;
        ensure_start(self);
        fill_start(self);
        gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "start");
        changed(self);
        return;
    }
    self->upgraded = g_str_has_prefix(uri, "https://");
    g_set_str(&self->uri, uri);
    self->pending = TRUE;
    if (gtk_widget_get_mapped(GTK_WIDGET(self)))
        load_now(self);
    else {
        apply_blocking(self);
        changed(self);
    }
}

static void on_load(WebKitWebView *v, WebKitLoadEvent event, BrowserTab *self)
{
    const char *uri = webkit_web_view_get_uri(v);
    if (event == WEBKIT_LOAD_STARTED || event == WEBKIT_LOAD_REDIRECTED) {
        if (event == WEBKIT_LOAD_STARTED)
            drop_asks(self);
        if (uri && !g_str_equal(uri, "about:blank"))
            g_set_str(&self->uri, uri);
        apply_blocking(self);
        gtk_stack_set_visible_child_name(GTK_STACK(self->stack), "web");
    } else if (event == WEBKIT_LOAD_COMMITTED && uri && g_str_equal(uri, "about:blank") && !g_str_equal(self->uri, uri)) {
        /* What WebKit does with ports that belong to other services. */
        problem(self, "network-error-symbolic", "This address is blocked", "Its port belongs to another kind of service, not to the web.");
        add_button(self, "Go back", "suggested-action", G_CALLBACK(on_back_to_safety));
        return;
    } else if (event == WEBKIT_LOAD_COMMITTED && uri) {
        g_set_str(&self->uri, uri);
        g_autofree char *origin = origin_of(uri), *zoom = store_site(origin, "zoom");
        double level = *zoom ? g_ascii_strtod(zoom, NULL) : 1;
        webkit_web_view_set_zoom_level(v, level >= 0.3 && level <= 5 ? level : 1);
        if (!self->private && g_strcmp0(uri, self->visited)) {
            store_visit(uri, "");
            g_set_str(&self->visited, uri);
        }
        session_changed();
    }
    changed(self);
}

/* Pages change their address without loading. */
static void on_uri(WebKitWebView *v, GParamSpec *spec, BrowserTab *self)
{
    const char *uri = webkit_web_view_get_uri(v);
    if (uri && *uri && *self->uri && !g_str_equal(uri, "about:blank") && !webkit_web_view_is_loading(v)) {
        g_set_str(&self->uri, uri);
        if (!self->private && g_strcmp0(uri, self->visited)) {
            store_visit(uri, webkit_web_view_get_title(v));
            g_set_str(&self->visited, uri);
        }
    }
    changed(self);
}

static void on_title(WebKitWebView *v, GParamSpec *spec, BrowserTab *self)
{
    const char *title = webkit_web_view_get_title(v), *uri = webkit_web_view_get_uri(v);
    if (!self->private && title && *title && uri)
        store_title(uri, title);
    changed(self);
}

static void on_progress(WebKitWebView *v, GParamSpec *spec, BrowserTab *self)
{
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(self->load), webkit_web_view_get_estimated_load_progress(v));
}

static void on_loading(WebKitWebView *v, GParamSpec *spec, BrowserTab *self)
{
    gtk_widget_set_opacity(self->load, webkit_web_view_is_loading(v) ? 1 : 0);
    changed(self);
}

typedef struct {
    GWeakRef tab;
    GCancellable *cancel;
    char *uri, *scheme;
} ExternalOpen;

static void external_open_free(ExternalOpen *req)
{
    g_weak_ref_clear(&req->tab);
    g_clear_object(&req->cancel);
    g_free(req->uri);
    g_free(req->scheme);
    g_free(req);
}

static void on_external_launch(GObject *source, GAsyncResult *result, gpointer data)
{
    ExternalOpen *req = data;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_app_info_launch_uris_finish(G_APP_INFO(source), result, &error);
    if (!g_cancellable_is_cancelled(req->cancel) && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        BrowserTab *self = g_weak_ref_get(&req->tab);
        if (self) {
            if (!ok && error)
                andesite_toast(GTK_WIDGET(self), "%s", error->message);
            g_object_unref(self);
        }
    }
    external_open_free(req);
}

static void on_external_app(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    ExternalOpen *req = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GAppInfo) app = g_app_info_get_default_for_uri_scheme_finish(result, &error);
    if (g_cancellable_is_cancelled(req->cancel) || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        external_open_free(req);
        return;
    }
    if (!app) {
        BrowserTab *self = g_weak_ref_get(&req->tab);
        if (self) {
            andesite_toast(GTK_WIDGET(self), "No app opens “%s” links", req->scheme);
            g_object_unref(self);
        }
        external_open_free(req);
        return;
    }
    g_autoptr(GList) uris = g_list_append(NULL, req->uri);
    g_app_info_launch_uris_async(app, uris, NULL, req->cancel, on_external_launch, req);
}

void browser_tab_open_external(BrowserTab *self, const char *uri)
{
    g_autofree char *scheme = g_uri_parse_scheme(uri);
    if (!scheme || g_str_equal(scheme, "javascript"))
        return;
    if (self->external_cancel) {
        g_cancellable_cancel(self->external_cancel);
        g_clear_object(&self->external_cancel);
    }
    self->external_cancel = g_cancellable_new();
    ExternalOpen *req = g_new0(ExternalOpen, 1);
    g_weak_ref_init(&req->tab, self);
    req->cancel = g_object_ref(self->external_cancel);
    req->uri = g_strdup(uri);
    req->scheme = g_steal_pointer(&scheme);
    g_app_info_get_default_for_uri_scheme_async(req->scheme, req->cancel, on_external_app, req);
}

static gboolean on_decide(WebKitWebView *v, WebKitPolicyDecision *decision, WebKitPolicyDecisionType type, BrowserTab *self)
{
    if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
        WebKitResponsePolicyDecision *r = WEBKIT_RESPONSE_POLICY_DECISION(decision);
        if (webkit_response_policy_decision_is_mime_type_supported(r) || !webkit_response_policy_decision_is_main_frame_main_resource(r))
            return FALSE;
        webkit_policy_decision_download(decision);
        return TRUE;
    }
    WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(decision));
    const char *uri = webkit_uri_request_get_uri(webkit_navigation_action_get_request(action));
    if (!address_is_web(uri)) {
        /* mailto:, magnet: and the like open their program, but only after a click. */
        g_autofree char *scheme = g_uri_parse_scheme(uri);
        if (!scheme || g_str_equal(scheme, "javascript"))
            return FALSE;
        if (webkit_navigation_action_is_user_gesture(action))
            browser_tab_open_external(self, uri);
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }
    guint button = webkit_navigation_action_get_mouse_button(action), mods = webkit_navigation_action_get_modifiers(action);
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION && webkit_navigation_action_get_navigation_type(action) == WEBKIT_NAVIGATION_TYPE_LINK_CLICKED &&
        (button == GDK_BUTTON_MIDDLE || (button == GDK_BUTTON_PRIMARY && (mods & GDK_CONTROL_MASK)))) {
        BrowserTab *tab = NULL;
        webkit_policy_decision_ignore(decision);
        g_signal_emit(self, signals[OPEN_TAB], 0, NULL, (mods & GDK_SHIFT_MASK) != 0, &tab);
        if (tab)
            browser_tab_open(tab, uri);
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *on_create(WebKitWebView *v, WebKitNavigationAction *action, BrowserTab *self)
{
    BrowserTab *tab = NULL;
    /* Windows that open by themselves are what pop-up blockers are for. */
    if (!webkit_navigation_action_is_user_gesture(action)) {
        andesite_toast(GTK_WIDGET(self), "A pop-up window was blocked");
        return NULL;
    }
    g_signal_emit(self, signals[OPEN_TAB], 0, v, TRUE, &tab);
    if (!tab)
        return NULL;
    g_set_str(&tab->uri, webkit_uri_request_get_uri(webkit_navigation_action_get_request(action)));
    gtk_stack_set_visible_child_name(GTK_STACK(tab->stack), "web");
    return GTK_WIDGET(tab->view);
}

static void on_close(WebKitWebView *v, BrowserTab *self) { g_signal_emit(self, signals[CLOSE], 0); }
static gboolean on_fullscreen(WebKitWebView *v, BrowserTab *self) { g_signal_emit(self, signals[FULLSCREEN], 0, TRUE); return FALSE; }
static gboolean on_unfullscreen(WebKitWebView *v, BrowserTab *self) { g_signal_emit(self, signals[FULLSCREEN], 0, FALSE); return FALSE; }

static void on_hover(WebKitWebView *v, WebKitHitTestResult *hit, guint mods, BrowserTab *self)
{
    const char *link = webkit_hit_test_result_context_is_link(hit) ? webkit_hit_test_result_get_link_uri(hit) : NULL;
    if (link) {
        g_autofree char *shown = address_for_display(link);
        gtk_label_set_text(GTK_LABEL(self->hint), shown);
    }
    gtk_widget_set_visible(self->hint, link != NULL);
}

static void on_notification_closed(WebKitNotification *n, gpointer data)
{
    g_autofree char *id = g_strdup_printf("web-%" G_GUINT64_FORMAT, webkit_notification_get_id(n));
    g_application_withdraw_notification(G_APPLICATION(browser_app()), id);
}

static gboolean on_notification(WebKitWebView *v, WebKitNotification *n, BrowserTab *self)
{
    g_autofree char *id = g_strdup_printf("web-%" G_GUINT64_FORMAT, webkit_notification_get_id(n));
    g_autofree char *origin = origin_of(webkit_web_view_get_uri(v)), *site = address_for_display(origin ? origin : "");
    g_autofree char *body = g_strdup_printf("%s\n%s", webkit_notification_get_body(n) ? webkit_notification_get_body(n) : "", site);
    g_autoptr(GNotification) out = g_notification_new(webkit_notification_get_title(n));
    g_notification_set_body(out, body);
    g_application_send_notification(G_APPLICATION(browser_app()), id, out);
    g_signal_connect(n, "closed", G_CALLBACK(on_notification_closed), NULL);
    return TRUE;
}

/* --- Find ----------------------------------------------------------------- */

static void on_find(GtkEditable *e, BrowserTab *self)
{
    WebKitFindController *f = webkit_web_view_get_find_controller(self->view);
    const char *text = gtk_editable_get_text(e);
    if (!*text) {
        webkit_find_controller_search_finish(f);
        gtk_label_set_text(GTK_LABEL(self->find_count), "");
        return;
    }
    guint options = WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE | WEBKIT_FIND_OPTIONS_WRAP_AROUND;
    webkit_find_controller_count_matches(f, text, options, 1000);
    webkit_find_controller_search(f, text, options, 1000);
}

static void on_counted(WebKitFindController *f, guint n, BrowserTab *self)
{
    if (!self->find_count)
        return;
    g_autofree char *text = n == 0 ? g_strdup("Not found") : n == 1 ? g_strdup("1 match") : n > 1000 ? g_strdup("Over 1000") : g_strdup_printf("%u matches", n);
    gtk_label_set_text(GTK_LABEL(self->find_count), text);
}

static void on_find_next(GtkWidget *w, BrowserTab *self) { webkit_find_controller_search_next(webkit_web_view_get_find_controller(self->view)); }
static void on_find_previous(GtkWidget *w, BrowserTab *self) { webkit_find_controller_search_previous(webkit_web_view_get_find_controller(self->view)); }

static void on_find_mode(GtkSearchBar *bar, GParamSpec *spec, BrowserTab *self)
{
    if (!gtk_search_bar_get_search_mode(bar)) {
        webkit_find_controller_search_finish(webkit_web_view_get_find_controller(self->view));
        gtk_widget_grab_focus(GTK_WIDGET(self->view));
    }
}

static GtkWidget *flat(const char *icon, const char *tip, GCallback fn, gpointer data);

static void ensure_find(BrowserTab *self)
{
    if (self->find_bar)
        return;
    /* Find bar */
    self->find_bar = gtk_search_bar_new();
    GtkWidget *find = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    self->find_entry = gtk_search_entry_new();
    andesite_label(self->find_entry, "Find in page");
    gtk_widget_set_size_request(self->find_entry, 300, -1);
    self->find_count = gtk_label_new(NULL);
    gtk_label_set_width_chars(GTK_LABEL(self->find_count), 11);
    gtk_widget_add_css_class(self->find_count, "dim-label");
    gtk_box_append(GTK_BOX(find), self->find_entry);
    gtk_box_append(GTK_BOX(find), self->find_count);
    gtk_box_append(GTK_BOX(find), flat("go-up-symbolic", "Previous match", G_CALLBACK(on_find_previous), self));
    gtk_box_append(GTK_BOX(find), flat("go-down-symbolic", "Next match", G_CALLBACK(on_find_next), self));
    gtk_search_bar_set_child(GTK_SEARCH_BAR(self->find_bar), find);
    gtk_search_bar_connect_entry(GTK_SEARCH_BAR(self->find_bar), GTK_EDITABLE(self->find_entry));
    gtk_search_bar_set_show_close_button(GTK_SEARCH_BAR(self->find_bar), TRUE);
    g_signal_connect(self->find_entry, "search-changed", G_CALLBACK(on_find), self);
    g_signal_connect(self->find_entry, "activate", G_CALLBACK(on_find_next), self);
    g_signal_connect(self->find_entry, "next-match", G_CALLBACK(on_find_next), self);
    g_signal_connect(self->find_entry, "previous-match", G_CALLBACK(on_find_previous), self);
    g_signal_connect(self->find_bar, "notify::search-mode-enabled", G_CALLBACK(on_find_mode), self);
    g_signal_connect(webkit_web_view_get_find_controller(self->view), "counted-matches", G_CALLBACK(on_counted), self);
    gtk_box_append(GTK_BOX(self), self->find_bar);
}

void browser_tab_show_find(BrowserTab *self)
{
    if (browser_tab_is_start(self) || !self->view)
        return;
    ensure_find(self);
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(self->find_bar), TRUE);
    gtk_widget_grab_focus(self->find_entry);
    gtk_editable_select_region(GTK_EDITABLE(self->find_entry), 0, -1);
}

/* --- Object --------------------------------------------------------------- */

static void browser_tab_dispose(GObject *object)
{
    BrowserTab *self = BROWSER_TAB(object);
    drop_asks(self);
    if (self->external_cancel) {
        g_cancellable_cancel(self->external_cancel);
        g_clear_object(&self->external_cancel);
    }
    if (self->view) {
        g_signal_handlers_disconnect_by_data(self->view, self);
        g_signal_handlers_disconnect_by_data(webkit_web_view_get_find_controller(self->view), self);
        g_clear_object(&self->view);
    }
    g_clear_object(&self->content);
    g_clear_object(&self->bad_certificate);
    g_clear_pointer(&self->uri, g_free);
    g_clear_pointer(&self->visited, g_free);
    g_clear_pointer(&self->failed_host, g_free);
    g_clear_pointer(&self->failed_message, g_free);
    g_clear_pointer(&self->bad_host, g_free);
    G_OBJECT_CLASS(browser_tab_parent_class)->dispose(object);
}

static void browser_tab_class_init(BrowserTabClass *class)
{
    G_OBJECT_CLASS(class)->dispose = browser_tab_dispose;
    GType t = G_TYPE_FROM_CLASS(class);
    signals[CHANGED] = g_signal_new("changed", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    /* (related view or NULL, select) -> new tab */
    signals[OPEN_TAB] = g_signal_new("open-tab", t, G_SIGNAL_RUN_LAST, 0, g_signal_accumulator_first_wins, NULL, NULL, BROWSER_TYPE_TAB, 2, WEBKIT_TYPE_WEB_VIEW, G_TYPE_BOOLEAN);
    signals[CLOSE] = g_signal_new("close", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    signals[FULLSCREEN] = g_signal_new("fullscreen", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
}

static void browser_tab_init(BrowserTab *self)
{
    self->uri = g_strdup("");
    gtk_orientable_set_orientation(GTK_ORIENTABLE(self), GTK_ORIENTATION_VERTICAL);
    g_signal_connect(self, "map", G_CALLBACK(on_map), self);
}

static GtkWidget *flat(const char *icon, const char *tip, GCallback fn, gpointer data)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", fn, data);
    return b;
}

static void ensure_view(BrowserTab *self, WebKitWebView *related)
{
    if (self->view)
        return;
    self->view = related
        ? g_object_new(WEBKIT_TYPE_WEB_VIEW, "related-view", related, "settings", browser_settings(), "user-content-manager", self->content, NULL)
        : g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", browser_context(), "network-session", browser_session(self->private),
                       "settings", browser_settings(), "user-content-manager", self->content, NULL);
    g_object_ref_sink(self->view);
    GtkWidget *overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(self->view));
    self->load = gtk_progress_bar_new();
    gtk_widget_add_css_class(self->load, "load");
    gtk_widget_set_valign(self->load, GTK_ALIGN_START);
    gtk_widget_set_opacity(self->load, 0);
    gtk_widget_set_can_target(self->load, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), self->load);
    self->hint = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(self->hint), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(self->hint), 90);
    gtk_widget_add_css_class(self->hint, "link-hint");
    gtk_widget_set_halign(self->hint, GTK_ALIGN_START);
    gtk_widget_set_valign(self->hint, GTK_ALIGN_END);
    gtk_widget_set_can_target(self->hint, FALSE);
    gtk_widget_set_visible(self->hint, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), self->hint);
    gtk_widget_set_vexpand(GTK_WIDGET(self->view), TRUE);
    gtk_stack_add_named(GTK_STACK(self->stack), overlay, "web");

    g_signal_connect(self->view, "load-changed", G_CALLBACK(on_load), self);
    g_signal_connect(self->view, "load-failed", G_CALLBACK(on_failed), self);
    g_signal_connect(self->view, "load-failed-with-tls-errors", G_CALLBACK(on_tls_failed), self);
    g_signal_connect(self->view, "web-process-terminated", G_CALLBACK(on_terminated), self);
    g_signal_connect(self->view, "permission-request", G_CALLBACK(on_permission), self);
    g_signal_connect(self->view, "decide-policy", G_CALLBACK(on_decide), self);
    g_signal_connect(self->view, "create", G_CALLBACK(on_create), self);
    g_signal_connect(self->view, "close", G_CALLBACK(on_close), self);
    g_signal_connect(self->view, "enter-fullscreen", G_CALLBACK(on_fullscreen), self);
    g_signal_connect(self->view, "leave-fullscreen", G_CALLBACK(on_unfullscreen), self);
    g_signal_connect(self->view, "mouse-target-changed", G_CALLBACK(on_hover), self);
    g_signal_connect(self->view, "show-notification", G_CALLBACK(on_notification), self);
    g_signal_connect(self->view, "notify::uri", G_CALLBACK(on_uri), self);
    g_signal_connect(self->view, "notify::title", G_CALLBACK(on_title), self);
    g_signal_connect(self->view, "notify::estimated-load-progress", G_CALLBACK(on_progress), self);
    g_signal_connect(self->view, "notify::is-loading", G_CALLBACK(on_loading), self);
    g_signal_connect_swapped(self->view, "notify::favicon", G_CALLBACK(changed), self);
    g_signal_connect_swapped(self->view, "notify::is-playing-audio", G_CALLBACK(changed), self);
    g_signal_connect_swapped(self->view, "notify::is-muted", G_CALLBACK(changed), self);
}

BrowserTab *browser_tab_new(gboolean private, WebKitWebView *related)
{
    BrowserTab *self = g_object_new(BROWSER_TYPE_TAB, NULL);
    self->private = private;
    self->content = webkit_user_content_manager_new();
    self->stack = gtk_stack_new();
    gtk_widget_set_vexpand(self->stack, TRUE);
    gtk_box_append(GTK_BOX(self), self->stack);
    if (related)
        ensure_view(self, related);
    /* No webkit_web_view_set_background_color(): a colour set there also lies behind pages that choose none, and their text
     * is black or white by the page's own colour scheme, which WebKit follows by itself. */
    apply_blocking(self);
    return self;
}
