/* History and bookmarks in one dialog. */
#include "browser.h"

#define ROW_BATCH_US 8000
#define ROW_BATCH_MAX 20

typedef struct {
    BrowserWindow *window;
    AdwDialog *dialog;
    GtkWidget *stack, *entry, *lists[2];
    GCancellable *search_cancel[2];
    guint search_generation[2];
    GPtrArray *pending_rows[2];
    guint next_row[2], row_idle[2];
    gboolean closed;
} Library;

typedef struct {
    GWeakRef dialog;
    GCancellable *cancel;
    char *text;
    int which;
    guint generation;
} LibrarySearch;

static void start_search(Library *l, int which);

typedef struct { GWeakRef dialog; int which, op; } LibraryForget;

static LibraryForget *forget_new(Library *l, int which, int op)
{
    /* Finish the requested deletion even when the last window closes. */
    g_application_hold(G_APPLICATION(browser_app()));
    LibraryForget *req = g_new0(LibraryForget, 1);
    g_weak_ref_init(&req->dialog, l->dialog);
    req->which = which;
    req->op = op;
    return req;
}

enum { FORGET_ONE, FORGET_SINCE, FORGET_BOOKMARK };

static void on_forget_done(GObject *source, GAsyncResult *result, gpointer data)
{
    LibraryForget *req = data;
    g_autoptr(GError) error = NULL;
    gboolean ok = req->op == FORGET_BOOKMARK ? store_set_bookmark_finish(result, &error)
                : req->op == FORGET_SINCE ? store_forget_since_finish(result, &error)
                : store_forget_finish(result, &error);
    AdwDialog *dialog = g_weak_ref_get(&req->dialog);
    if (dialog) {
        Library *l = g_object_get_data(G_OBJECT(dialog), "library");
        if (l && !l->closed) {
            if (!ok && error)
                andesite_toast(GTK_WIDGET(l->window), "%s", error->message);
            start_search(l, req->which);
        }
        g_object_unref(dialog);
    } else if (!ok && error) {
        g_message("history: %s", error->message);
    }
    g_weak_ref_clear(&req->dialog);
    g_free(req);
    g_application_release(G_APPLICATION(browser_app()));
}

static void on_row(GtkListBox *box, GtkListBoxRow *row, Library *l)
{
    const char *uri = g_object_get_data(G_OBJECT(row), "uri");
    if (uri) {
        browser_window_open(l->window, uri, TRUE);
        adw_dialog_close(l->dialog);
    }
}

static void on_remove(GtkButton *b, Library *l)
{
    GtkWidget *row = gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_LIST_BOX_ROW);
    g_autofree char *uri = g_strdup(g_object_get_data(G_OBJECT(row), "uri"));
    int which = gtk_widget_get_parent(row) == l->lists[1];
    gtk_list_box_remove(GTK_LIST_BOX(l->lists[which]), row);
    if (which)
        store_set_bookmark_async(uri, NULL, FALSE, NULL, on_forget_done, forget_new(l, which, FORGET_BOOKMARK));
    else
        store_forget_async(uri, NULL, on_forget_done, forget_new(l, which, FORGET_ONE));
}

static char *day(gint64 time)
{
    g_autoptr(GDateTime) t = g_date_time_new_from_unix_local(time), now = g_date_time_new_now_local(), yesterday = g_date_time_add_days(now, -1);
    int a, b, c, x, y, z, u, v, w;
    g_date_time_get_ymd(t, &a, &b, &c);
    g_date_time_get_ymd(now, &x, &y, &z);
    g_date_time_get_ymd(yesterday, &u, &v, &w);
    return a == x && b == y && c == z ? g_strdup("Today") : a == u && b == v && c == w ? g_strdup("Yesterday") : g_date_time_format(t, "%A, %-d %B %Y");
}

static void header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
    const char *d = g_object_get_data(G_OBJECT(row), "day"), *e = before ? g_object_get_data(G_OBJECT(before), "day") : NULL;
    if (!d || g_strcmp0(d, e) == 0) {
        gtk_list_box_row_set_header(row, NULL);
        return;
    }
    GtkWidget *label = gtk_label_new(d);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, "heading");
    gtk_widget_set_margin_top(label, 14);
    gtk_widget_set_margin_bottom(label, 6);
    gtk_widget_set_margin_start(label, 12);
    gtk_list_box_row_set_header(row, label);
}

static void stop_rows(Library *l, int which)
{
    g_clear_handle_id(&l->row_idle[which], g_source_remove);
    g_clear_pointer(&l->pending_rows[which], g_ptr_array_unref);
    l->next_row[which] = 0;
}

static void add_row(Library *l, int which, Entry *e)
{
    GtkWidget *row = adw_action_row_new(), *remove = gtk_button_new_from_icon_name("user-trash-symbolic");
    g_autofree char *shown = address_for_display(e->uri);
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), *e->title ? e->title : shown);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), shown);
    adw_action_row_set_title_lines(ADW_ACTION_ROW(row), 1);
    adw_action_row_set_subtitle_lines(ADW_ACTION_ROW(row), 1);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    gtk_widget_add_css_class(remove, "flat");
    gtk_widget_set_valign(remove, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(remove, "Remove");
    g_signal_connect(remove, "clicked", G_CALLBACK(on_remove), l);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), remove);
    g_object_set_data_full(G_OBJECT(row), "uri", g_strdup(e->uri), g_free);
    if (!which)
        g_object_set_data_full(G_OBJECT(row), "day", day(e->time), g_free);
    gtk_list_box_append(GTK_LIST_BOX(l->lists[which]), row);
}

/* Build one screenful now and the rest from idle callbacks, so a large search
 * never holds the main loop for the whole list. */
static gboolean add_rows(Library *l, int which)
{
    if (l->closed || !l->pending_rows[which]) {
        l->row_idle[which] = 0;
        return G_SOURCE_REMOVE;
    }
    gint64 until = g_get_monotonic_time() + ROW_BATCH_US;
    guint added = 0;
    do {
        Entry *e = l->pending_rows[which]->pdata[l->next_row[which]++];
        add_row(l, which, e);
        added++;
    } while (l->next_row[which] < l->pending_rows[which]->len && added < ROW_BATCH_MAX &&
             g_get_monotonic_time() < until);
    if (l->next_row[which] >= l->pending_rows[which]->len) {
        g_clear_pointer(&l->pending_rows[which], g_ptr_array_unref);
        l->row_idle[which] = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean add_history_rows(gpointer data) { return add_rows(data, 0); }
static gboolean add_bookmarks_rows(gpointer data) { return add_rows(data, 1); }

static void show_items(Library *l, int which, GPtrArray *items)
{
    stop_rows(l, which);
    gtk_list_box_remove_all(GTK_LIST_BOX(l->lists[which]));
    if (items->len == 0)
        return;
    l->pending_rows[which] = g_ptr_array_ref(items);
    l->next_row[which] = 0;
    /* A normal-priority, continuously ready source starves GTK layout and
     * redraw: the first batch exists but cannot be painted until the last. */
    if (add_rows(l, which))
        l->row_idle[which] = g_idle_add(which ? add_bookmarks_rows : add_history_rows, l);
}

static void on_library_search(GObject *source, GAsyncResult *result, gpointer data)
{
    LibrarySearch *req = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GPtrArray) items = req->which ? store_bookmarks_finish(result, &error) : store_history_finish(result, &error);
    AdwDialog *dialog = g_weak_ref_get(&req->dialog);
    if (dialog) {
        Library *l = g_object_get_data(G_OBJECT(dialog), "library");
        if (l && !l->closed && items && l->search_generation[req->which] == req->generation &&
            g_str_equal(gtk_editable_get_text(GTK_EDITABLE(l->entry)), req->text))
            show_items(l, req->which, items);
        g_object_unref(dialog);
    }
    g_weak_ref_clear(&req->dialog);
    g_clear_object(&req->cancel);
    g_free(req->text);
    g_free(req);
}

static void start_search(Library *l, int which)
{
    if (l->closed)
        return;
    stop_rows(l, which);
    if (l->search_cancel[which]) {
        g_cancellable_cancel(l->search_cancel[which]);
        g_clear_object(&l->search_cancel[which]);
    }
    l->search_generation[which]++;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(l->entry));
    LibrarySearch *req = g_new0(LibrarySearch, 1);
    g_weak_ref_init(&req->dialog, l->dialog);
    req->cancel = g_cancellable_new();
    req->text = g_strdup(text);
    req->which = which;
    req->generation = l->search_generation[which];
    l->search_cancel[which] = g_object_ref(req->cancel);
    if (which)
        store_bookmarks_async(text, req->cancel, on_library_search, req);
    else
        store_history_async(text, 400, req->cancel, on_library_search, req);
}

static void on_search(GtkEditable *e, Library *l) { start_search(l, 0); start_search(l, 1); }

static void on_clear_reply(AdwAlertDialog *d, const char *reply, Library *l)
{
    if (l->closed || (!g_str_equal(reply, "hour") && !g_str_equal(reply, "day") && !g_str_equal(reply, "all")))
        return;
    gint64 now = g_get_real_time() / G_USEC_PER_SEC;
    store_forget_since_async(g_str_equal(reply, "hour") ? now - 3600 : g_str_equal(reply, "day") ? now - 86400 : 0,
                             NULL, on_forget_done, forget_new(l, 0, FORGET_SINCE));
}

static void on_clear(GtkButton *b, Library *l)
{
    AdwDialog *d = adw_alert_dialog_new("Clear history", "Pages you visited are removed from the history and from suggestions.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "Cancel", "hour", "Last hour", "day", "Last day", "all", "Everything", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "all", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(d), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
    g_signal_connect(d, "response", G_CALLBACK(on_clear_reply), l);
    adw_dialog_present(d, GTK_WIDGET(l->dialog));
}

static void on_page_changed(AdwViewStack *stack, GParamSpec *spec, GtkWidget *clear)
{
    gtk_widget_set_visible(clear, g_str_equal(adw_view_stack_get_visible_child_name(stack), "history"));
}

static void stop_library(Library *l)
{
    l->closed = TRUE;
    for (int i = 0; i < 2; i++) {
        if (l->search_cancel[i])
            g_cancellable_cancel(l->search_cancel[i]);
        g_clear_object(&l->search_cancel[i]);
        stop_rows(l, i);
    }
}

static void library_free(gpointer data)
{
    stop_library(data);
    g_free(data);
}

static void on_closed(AdwDialog *d, Library *l) { stop_library(l); }

static void on_window_removed(GtkApplication *app, GtkWindow *window, AdwDialog *dialog)
{
    Library *l = g_object_get_data(G_OBJECT(dialog), "library");
    if (l && !l->closed && (GtkWindow *)l->window == window)
        stop_library(l);
}

void library_show(BrowserWindow *window, const char *page)
{
    static const char *const names[] = { "history", "bookmarks" }, *const titles[] = { "History", "Bookmarks" };
    static const char *const icons[] = { "document-open-recent-symbolic", "starred-symbolic" };
    Library *l = g_new0(Library, 1);
    l->window = window;
    l->dialog = adw_dialog_new();
    adw_dialog_set_title(l->dialog, "Library");
    adw_dialog_set_content_width(l->dialog, 680);
    adw_dialog_set_content_height(l->dialog, 620);
    GtkWidget *view = adw_toolbar_view_new(), *bar = adw_header_bar_new(), *switcher = adw_view_switcher_new();
    l->stack = adw_view_stack_new();
    l->entry = gtk_search_entry_new();
    g_object_set(l->entry, "placeholder-text", "Search titles and addresses", NULL);
    andesite_label(l->entry, "Search titles and addresses");
    for (int i = 0; i < 2; i++) {
        GtkWidget *scroll = gtk_scrolled_window_new(), *clamp = adw_clamp_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *empty = gtk_label_new(i ? "No bookmarks yet" : "No pages here");
        l->lists[i] = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(l->lists[i]), GTK_SELECTION_NONE);
        gtk_widget_add_css_class(l->lists[i], i ? "boxed-list" : "navigation-sidebar");
        gtk_widget_add_css_class(empty, "dim-label");
        gtk_widget_set_margin_top(empty, 60);
        gtk_widget_set_margin_bottom(empty, 60);
        gtk_list_box_set_placeholder(GTK_LIST_BOX(l->lists[i]), empty);
        if (!i)
            gtk_list_box_set_header_func(GTK_LIST_BOX(l->lists[i]), header, NULL, NULL);
        g_signal_connect(l->lists[i], "row-activated", G_CALLBACK(on_row), l);
        gtk_widget_set_margin_start(box, 12);
        gtk_widget_set_margin_end(box, 12);
        gtk_widget_set_margin_bottom(box, 18);
        gtk_box_append(GTK_BOX(box), l->lists[i]);
        adw_clamp_set_child(ADW_CLAMP(clamp), box);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), clamp);
        adw_view_stack_add_titled_with_icon(ADW_VIEW_STACK(l->stack), scroll, names[i], titles[i], icons[i]);
    }
    adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(l->stack));
    adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(bar), switcher);
    GtkWidget *clear = gtk_button_new_with_label("Clear…");
    g_signal_connect(clear, "clicked", G_CALLBACK(on_clear), l);
    adw_header_bar_pack_start(ADW_HEADER_BAR(bar), clear);
    GtkWidget *search = adw_clamp_new();
    adw_clamp_set_child(ADW_CLAMP(search), l->entry);
    gtk_widget_set_margin_start(search, 12);
    gtk_widget_set_margin_end(search, 12);
    gtk_widget_set_margin_bottom(search, 10);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), bar);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), search);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), l->stack);
    adw_dialog_set_child(l->dialog, view);
    adw_view_stack_set_visible_child_name(ADW_VIEW_STACK(l->stack), page);
    on_page_changed(ADW_VIEW_STACK(l->stack), NULL, clear);
    g_signal_connect(l->stack, "notify::visible-child", G_CALLBACK(on_page_changed), clear);
    g_signal_connect(l->entry, "search-changed", G_CALLBACK(on_search), l);
    g_object_set_data_full(G_OBJECT(l->dialog), "library", l, library_free);
    g_signal_connect(l->dialog, "closed", G_CALLBACK(on_closed), l);
    /* Destroying a window need not finalize its dialog immediately: for
     * example, an asynchronous file open can retain the window. */
    GtkApplication *app = gtk_window_get_application(GTK_WINDOW(window));
    if (app)
        g_signal_connect_object(app, "window-removed", G_CALLBACK(on_window_removed), l->dialog, 0);
    adw_dialog_present(l->dialog, GTK_WIDGET(window));
    gtk_widget_grab_focus(l->entry);
    start_search(l, 0);
    start_search(l, 1);
}
