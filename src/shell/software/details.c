/* The page of one app or package, installed, available or in a file. */
#include "software.h"

typedef struct {
    char *package, *file; /* file: the .qpk this page is about */
    GtkWidget *box, *buttons, *progress;
    GVariant *details;
    char *error;
    GCancellable *cancel;
    gboolean shown, ask_remove, installing;
} Page;

static const char *title_of(Page *p, App *app)
{
    return app && !p->file ? app->name : p->package ? p->package : "";
}

static void on_install(GtkButton *button, gpointer data)
{
    Page *p = data;
    const char *names[] = { p->file ? p->file : p->package, NULL };
    g_autofree char *reason = g_strdup_printf("Install %s", title_of(p, store_app_of(p->package)));
    store_start(GTK_WIDGET(p->box), "Install", names, p->package, reason);
}

static void on_open(GtkButton *button, gpointer data)
{
    App *app = store_app_of(((Page *)data)->package);
    if (app && !andesite_launch(app->id, NULL))
        andesite_toast(GTK_WIDGET(button), "%s could not be started", app->name);
}

static void on_remove_answer(AdwAlertDialog *dialog, const char *answer, gpointer data)
{
    Page *p = g_object_get_data(data, "page");
    if (!g_str_equal(answer, "remove"))
        return;
    const char *names[] = { p->package, NULL };
    g_autofree char *reason = g_strdup_printf("Remove %s", title_of(p, store_app_of(p->package)));
    store_start(p->box, "Remove", names, p->package, reason);
}

static void on_remove(GtkButton *button, gpointer data)
{
    Page *p = data;
    App *app = store_app_of(p->package);
    g_auto(GStrv) by = p->details ? andesite_dict_strv(p->details, "required_by") : NULL;
    if (by && *by) {
        g_autofree char *list = g_strjoinv(", ", by);
        AdwDialog *d = adw_alert_dialog_new("It Is Still Needed", NULL);
        adw_alert_dialog_format_body(ADW_ALERT_DIALOG(d), "These need %s: %s. Remove them first.", title_of(p, app), list);
        adw_alert_dialog_add_response(ADW_ALERT_DIALOG(d), "close", "Close");
        adw_dialog_present(d, p->box);
        return;
    }
    AdwDialog *d = adw_alert_dialog_new(NULL, "Your own files and settings stay where they are.");
    adw_alert_dialog_format_heading(ADW_ALERT_DIALOG(d), "Remove %s?", title_of(p, app));
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "Cancel", "remove", "Remove", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "remove", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
    g_signal_connect_object(d, "response", G_CALLBACK(on_remove_answer), p->box, 0);
    adw_dialog_present(d, p->box);
}

static void on_link(GtkWidget *row, gpointer data)
{
    g_autoptr(GtkUriLauncher) l = gtk_uri_launcher_new(g_object_get_data(G_OBJECT(row), "url"));
    gtk_uri_launcher_launch(l, GTK_WINDOW(gtk_widget_get_root(row)), NULL, NULL, NULL);
}

static GtkWidget *fact(GtkWidget *group, const char *title, const char *value)
{
    GtkWidget *row = adw_action_row_new(), *label = gtk_label_new(value);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_xalign(GTK_LABEL(label), 1);
    gtk_label_set_width_chars(GTK_LABEL(label), MIN(g_utf8_strlen(value, -1), 40));
    gtk_widget_set_tooltip_text(label, value);
    gtk_widget_add_css_class(label, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
    return row;
}

static void names_row(GtkWidget *group, const char *title, char **names)
{
    guint n = names ? g_strv_length(names) : 0;
    if (!n)
        return;
    GtkWidget *row = adw_expander_row_new(), *label = gtk_label_new(NULL);
    g_autofree char *text = g_strjoinv(", ", names), *count = g_strdup_printf("%u", n);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    andesite_label(row, title);
    adw_expander_row_add_suffix(ADW_EXPANDER_ROW(row), gtk_label_new(count));
    gtk_label_set_text(GTK_LABEL(label), text);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_widget_set_margin_top(label, 12);
    gtk_widget_set_margin_bottom(label, 12);
    gtk_widget_set_margin_start(label, 12);
    gtk_widget_set_margin_end(label, 12);
    adw_expander_row_add_row(ADW_EXPANDER_ROW(row), label);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}

static void add_button(Page *p, const char *label, const char *css, GCallback fn)
{
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "pill");
    if (css)
        gtk_widget_add_css_class(b, css);
    g_signal_connect(b, "clicked", fn, p);
    gtk_box_append(GTK_BOX(p->buttons), b);
}

static void fill(gpointer data)
{
    Page *p = data;
    App *app = p->package ? store_app_of(p->package) : NULL;
    GVariant *d = p->details;
    GtkWidget *focus = gtk_widget_get_root(p->box) ? gtk_root_get_focus(gtk_widget_get_root(p->box)) : NULL;
    gboolean take = !p->shown || !focus || gtk_widget_is_ancestor(focus, p->box);
    widget_clear(p->box);
    if (!d) {
        GtkWidget *w;
        if (p->error) {
            w = adw_status_page_new();
            adw_status_page_set_icon_name(ADW_STATUS_PAGE(w), "dialog-error-symbolic");
            adw_status_page_set_title(ADW_STATUS_PAGE(w), p->file ? "This File Cannot Be Installed" : "Not Available");
            g_autofree char *safe = g_markup_escape_text(p->error, -1);
            adw_status_page_set_description(ADW_STATUS_PAGE(w), safe);
        } else {
            w = gtk_spinner_new();
            gtk_spinner_start(GTK_SPINNER(w));
            gtk_widget_set_size_request(w, 32, 32);
        }
        gtk_widget_set_vexpand(w, TRUE);
        gtk_box_append(GTK_BOX(p->box), w);
        return;
    }

    /* Header */
    gboolean installed = andesite_dict_bool(d, "installed");
    const char *summary = app && *app->summary && !p->file ? app->summary : andesite_dict_string(d, "summary");
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *title = gtk_label_new(title_of(p, app)), *sub = gtk_label_new(summary);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_label_set_wrap(GTK_LABEL(title), TRUE);
    gtk_widget_add_css_class(title, "title-1");
    gtk_label_set_xalign(GTK_LABEL(sub), 0);
    gtk_label_set_wrap(GTK_LABEL(sub), TRUE);
    gtk_widget_add_css_class(sub, "dim-label");
    gtk_box_append(GTK_BOX(texts), title);
    gtk_box_append(GTK_BOX(texts), sub);
    p->buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_top(p->buttons, 12);
    if (store_job(p->package)) {
        /* the bar below says what is going on */
    } else if (p->file) {
        add_button(p, installed ? "Install This Version" : "Install", "suggested-action", G_CALLBACK(on_install));
    } else if (installed) {
        if (app)
            add_button(p, "Open", "suggested-action", G_CALLBACK(on_open));
        add_button(p, "Remove", app ? NULL : "destructive-action", G_CALLBACK(on_remove));
    } else
        add_button(p, "Install", "suggested-action", G_CALLBACK(on_install));
    gtk_box_append(GTK_BOX(texts), p->buttons);
    gtk_box_append(GTK_BOX(texts), job_bar_new(p->package));
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    GtkWidget *icon = app_icon(app ? app->icon : "package-x-generic", 112);
    gtk_widget_set_valign(icon, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(head), icon);
    gtk_box_append(GTK_BOX(head), texts);
    gtk_box_append(GTK_BOX(p->box), head);

    /* The main button has the focus at first, and gets it back when the page is rebuilt. */
    if (take && gtk_widget_get_first_child(p->buttons))
        gtk_widget_grab_focus(gtk_widget_get_first_child(p->buttons));
    p->shown = TRUE;

    if (p->ask_remove && installed && !store_job(p->package)) {
        p->ask_remove = FALSE;
        on_remove(NULL, p);
    }

    if (p->file) {
        GtkWidget *warn = adw_preferences_group_new(), *row = adw_action_row_new();
        GtkWidget *image = gtk_image_new_from_icon_name("dialog-warning-symbolic");
        gtk_widget_add_css_class(image, "warning");
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Only install files you trust");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "This package did not come from the Andesite repository. "
                                                         "Nobody has checked who made it, and it can change the whole system.");
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), image);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(warn), row);
        gtk_box_append(GTK_BOX(p->box), warn);
    }

    /* Facts */
    GtkWidget *group = adw_preferences_group_new();
    g_autofree char *download = g_format_size(andesite_dict_uint(d, "size")), *disk = g_format_size(andesite_dict_uint(d, "installed_size"));
    const char *update = andesite_dict_string(d, "update"), *license = andesite_dict_string(d, "license"), *url = andesite_dict_string(d, "url");
    fact(group, "Version", andesite_dict_string(d, "version"));
    if (*update) {
        GtkWidget *row = fact(group, "Update Available", update);
        gtk_widget_add_css_class(row, "accent");
    }
    if (!installed && !p->file)
        fact(group, "Download", download);
    fact(group, "Space on Disk", disk);
    if (*license)
        fact(group, "Licence", license);
    if (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://")) {
        GtkWidget *row = fact(group, "Website", url);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("adw-external-link-symbolic"));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
        g_object_set_data_full(G_OBJECT(row), "url", g_strdup(url), g_free);
        g_signal_connect(row, "activated", G_CALLBACK(on_link), NULL);
    }
    if (app || p->file)
        fact(group, "Package", p->package);
    gtk_box_append(GTK_BOX(p->box), group);

    GtkWidget *more = adw_preferences_group_new();
    g_auto(GStrv) needs = andesite_dict_strv(d, "depends"), by = andesite_dict_strv(d, "required_by"), files = andesite_dict_strv(d, "files");
    names_row(more, "Uses", needs);
    names_row(more, "Used By", by);
    names_row(more, "Files", files);
    if ((needs && *needs) || (by && *by) || (files && *files))
        gtk_box_append(GTK_BOX(p->box), more);
    else {
        g_object_ref_sink(more);
        g_object_unref(more);
    }
}

static void on_details(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Page *p = data;
    g_clear_pointer(&p->details, g_variant_unref);
    g_clear_pointer(&p->error, g_free);
    if (reply)
        p->details = g_variant_get_child_value(reply, 0);
    else
        p->error = andesite_error_text(error);
    fill(p);
}

static void reload(gpointer data)
{
    Page *p = data;
    fill(p);
    if (p->file)
        return;
    if (p->cancel)
        g_cancellable_cancel(p->cancel);
    g_clear_object(&p->cancel);
    p->cancel = g_cancellable_new();
    andesite_call("Packages", "Details", g_variant_new("(s)", p->package), NULL, p->cancel, on_details, p);
}

static void page_free(gpointer data)
{
    Page *p = data;
    if (p->cancel)
        g_cancellable_cancel(p->cancel);
    g_clear_object(&p->cancel);
    g_clear_pointer(&p->details, g_variant_unref);
    g_free(p->error);
    g_free(p->package);
    g_free(p->file);
    g_free(p);
}

static AdwNavigationPage *page_new(Page *p, const char *title)
{
    p->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    g_object_set_data_full(G_OBJECT(p->box), "page", p, page_free);
    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page_scroller(p->box, 760));
    return adw_navigation_page_new(view, title);
}

AdwNavigationPage *details_page_new(const char *package, gboolean ask_remove)
{
    Page *p = g_new0(Page, 1);
    App *app = store_app_of(package);
    p->package = g_strdup(package);
    p->ask_remove = ask_remove;
    AdwNavigationPage *page = page_new(p, app ? app->name : package);
    store_watch(p->box, reload, p);
    return page;
}

/* --- a .qpk file: quarry reads it, as the person who opened it --- */

static void on_inspected(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autofree char *out = NULL, *err = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &out, &err, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Page *p = data;
    if (!ok || !g_subprocess_get_successful(G_SUBPROCESS(source))) {
        const char *text = err ? strstr(err, "error: ") : NULL;
        p->error = g_strchomp(g_strdup(text ? text + 7 : "The file is damaged or not a package."));
        fill(p);
        return;
    }
    GVariantDict d;
    g_autoptr(GPtrArray) needs = g_ptr_array_new();
    g_auto(GStrv) lines = g_strsplit(out, "\n", -1);
    g_variant_dict_init(&d, NULL);
    g_variant_dict_insert(&d, "installed", "b", FALSE);
    for (char **l = lines; *l; l++) {
        char *v = strstr(*l, " = ");
        if (!v)
            continue;
        *v = 0;
        v += 3;
        if (g_str_equal(*l, "name"))
            p->package = g_strdup(v);
        else if (g_str_equal(*l, "size"))
            g_variant_dict_insert(&d, "installed_size", "t", g_ascii_strtoull(v, NULL, 10));
        else if (g_str_equal(*l, "installed"))
            g_variant_dict_insert(&d, "installed", "b", TRUE);
        else if (g_str_equal(*l, "depend"))
            g_ptr_array_add(needs, v);
        else if (g_str_equal(*l, "version") || g_str_equal(*l, "summary") || g_str_equal(*l, "url") || g_str_equal(*l, "license"))
            g_variant_dict_insert(&d, *l, "s", v);
    }
    g_variant_dict_insert_value(&d, "depends", g_variant_new_strv((const char *const *)needs->pdata, needs->len));
    p->details = g_variant_ref_sink(g_variant_dict_end(&d));
    if (!p->package)
        p->package = g_strdup("");
    store_watch(p->box, fill, p);
}

static void on_file_job(gpointer data) /* after a successful installation show the real thing */
{
    Page *p = data;
    if (!p->file)
        return;
    if (p->package && *p->package && store_job(p->package)) {
        p->installing = TRUE;
        return;
    }
    if (!p->installing)
        return;
    p->installing = FALSE;
    gboolean ok = FALSE;
    if (store_take_result(p->package, &ok) && ok) {
        g_clear_pointer(&p->file, g_free);
        g_clear_pointer(&p->details, g_variant_unref);
        g_clear_pointer(&p->error, g_free);
        reload(p);
    } else {
        /* A failed or cancelled installation leaves the file page in place so it can be tried again. */
        fill(p);
    }
}

AdwNavigationPage *file_page_new(const char *path)
{
    Page *p = g_new0(Page, 1);
    g_autofree char *base = g_path_get_basename(path);
    g_autoptr(GError) error = NULL;
    p->file = g_strdup(path);
    p->cancel = g_cancellable_new();
    AdwNavigationPage *page = page_new(p, base);
    fill(p);
    store_watch(p->box, on_file_job, p);
    g_autoptr(GSubprocess) q = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, &error,
                                                "quarry", "--porcelain", "info", "--", path, NULL);
    if (q)
        g_subprocess_communicate_utf8_async(q, NULL, p->cancel, on_inspected, p);
    else {
        p->error = g_strdup(error->message);
        fill(p);
    }
    return page;
}
