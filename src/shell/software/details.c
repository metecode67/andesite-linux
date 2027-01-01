/* The page of one app or package, installed, available or in a file. */
#include "software.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum { FILE_APPIMAGE, FILE_QPK, FILE_DEB } FileKind;

typedef struct {
    char *package, *file; /* file: the .qpk or .deb this page is about */
    FileKind kind;
    GtkWidget *box, *buttons, *progress;
    GVariant *details;
    char *error;
    GCancellable *cancel;
    gboolean shown, ask_remove, installing, need_foreign; /* need_foreign: a .deb, and quarry-debian is not here */
} Page;

static gboolean has_suffix_ci(const char *path, const char *suffix)
{
    gsize path_len = strlen(path), suffix_len = strlen(suffix);
    return path_len >= suffix_len && g_ascii_strcasecmp(path + path_len - suffix_len, suffix) == 0;
}

/* Identify package files by content so a renamed download still opens correctly; the
 * case-insensitive suffix is the fallback for a damaged or unreadable package file. */
static FileKind file_kind(const char *path)
{
    unsigned char magic[64];
    ssize_t n = -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
            do
                n = read(fd, magic, sizeof magic);
            while (n < 0 && errno == EINTR);
        }
        close(fd);
    }
    if (n >= 4 && magic[0] == 0x28 && magic[1] == 0xb5 && magic[2] == 0x2f && magic[3] == 0xfd)
        return FILE_QPK;
    if (n >= 21 && memcmp(magic, "!<arch>\n", 8) == 0 && memcmp(magic + 8, "debian-binary", 13) == 0)
        return FILE_DEB;
    if (has_suffix_ci(path, ".qpk"))
        return FILE_QPK;
    if (has_suffix_ci(path, ".deb"))
        return FILE_DEB;
    return FILE_APPIMAGE;
}

static const char *title_of(Page *p, App *app)
{
    if (app && !p->file)
        return app->name;
    return !p->package ? "" : p->file && foreign_package(p->package) ? p->package + strlen("debian-") : p->package;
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

GtkWidget *page_fact(GtkWidget *group, const char *title, const char *value)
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

void page_button(GtkWidget *buttons, const char *label, const char *css, GCallback fn, gpointer data)
{
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "pill");
    if (css)
        gtk_widget_add_css_class(b, css);
    g_signal_connect(b, "clicked", fn, data);
    gtk_box_append(GTK_BOX(buttons), b);
}

/* The icon with the name, a line about it, and below that buttons and what is going on. */
GtkWidget *page_header(const char *icon_name, const char *name, const char *summary, GtkWidget *buttons, GtkWidget *state)
{
    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *title = gtk_label_new(name), *sub = gtk_label_new(summary), *icon = app_icon(icon_name, 112);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_label_set_wrap(GTK_LABEL(title), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(title), PANGO_WRAP_WORD_CHAR);
    gtk_widget_add_css_class(title, "title-1");
    gtk_label_set_xalign(GTK_LABEL(sub), 0);
    gtk_label_set_wrap(GTK_LABEL(sub), TRUE);
    gtk_widget_add_css_class(sub, "dim-label");
    gtk_box_append(GTK_BOX(texts), title);
    gtk_box_append(GTK_BOX(texts), sub);
    gtk_widget_set_margin_top(buttons, 12);
    gtk_box_append(GTK_BOX(texts), buttons);
    gtk_box_append(GTK_BOX(texts), state);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(icon, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(head), icon);
    gtk_box_append(GTK_BOX(head), texts);
    return head;
}

void page_note(GtkWidget *box, const char *icon, const char *css, const char *title, const char *text)
{
    GtkWidget *group = adw_preferences_group_new(), *row = adw_action_row_new(), *image = gtk_image_new_from_icon_name(icon);
    if (css)
        gtk_widget_add_css_class(image, css);
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), image);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
    gtk_box_append(GTK_BOX(box), group);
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
        } else if (p->need_foreign) {
            w = adw_status_page_new();
            adw_status_page_set_icon_name(ADW_STATUS_PAGE(w), "package-x-generic");
            adw_status_page_set_title(ADW_STATUS_PAGE(w), "This Program Was Made for Debian");
            adw_status_page_set_description(ADW_STATUS_PAGE(w), "Turn on programs from Debian to install it. The libraries that it needs come from there.");
            adw_status_page_set_child(ADW_STATUS_PAGE(w), foreign_group());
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
    gboolean foreign = !p->file && foreign_package(p->package);
    const char *problem = andesite_dict_string(d, "problem");
    const char *summary = app && *app->summary && !p->file ? app->summary : andesite_dict_string(d, "summary");
    p->buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    if (store_job(p->package)) {
        /* the bar below says what is going on */
    } else if (*problem) {
        /* said below */
    } else if (p->file) {
        page_button(p->buttons, installed ? "Install This Version" : "Install", "suggested-action", G_CALLBACK(on_install), p);
    } else if (installed) {
        if (app)
            page_button(p->buttons, "Open", "suggested-action", G_CALLBACK(on_open), p);
        page_button(p->buttons, "Remove", app ? NULL : "destructive-action", G_CALLBACK(on_remove), p);
    } else
        page_button(p->buttons, "Install", "suggested-action", G_CALLBACK(on_install), p);
    gtk_box_append(GTK_BOX(p->box), page_header(app ? app->icon : "package-x-generic", title_of(p, app), summary, p->buttons, job_bar_new(p->package)));

    /* The main button has the focus at first, and gets it back when the page is rebuilt. */
    if (take && gtk_widget_get_first_child(p->buttons))
        gtk_widget_grab_focus(gtk_widget_get_first_child(p->buttons));
    p->shown = TRUE;

    if (p->ask_remove && installed && !store_job(p->package)) {
        p->ask_remove = FALSE;
        on_remove(NULL, p);
    }

    if (*problem)
        page_note(p->box, "dialog-warning-symbolic", "warning", "This program cannot be installed", problem);
    if (p->file && foreign_package(p->package))
        page_note(p->box, "dialog-warning-symbolic", "warning", "Only install files you trust",
             "This package was made for Debian or a system like it. Nobody has checked who made it, and the program can read and change your files.");
    else if (p->file)
        page_note(p->box, "dialog-warning-symbolic", "warning", "Only install files you trust",
             "This package did not come from the Andesite repository. Nobody has checked who made it, and it can change the whole system.");
    else if (foreign && installed && foreign_from_file(p->package))
        page_note(p->box, "dialog-information-symbolic", NULL, "From a File",
             "Somebody installed it from a .deb file, and nobody has checked who made it. It gets no updates here. "
             "Like every program, it can read and change your files.");
    else if (foreign) {
        const char *source = andesite_dict_string(d, "source");
        g_autofree char *title = g_strdup_printf("From %.*s", *source ? (int)strcspn(source, ",") : 80, *source ? source : foreign_title());
        page_note(p->box, "dialog-information-symbolic", NULL, title,
             "It was made and signed there, and the signature is checked. It was not made for Andesite, so parts of it may not work. "
             "Like every program, it can read and change your files.");
    }

    /* Facts */
    GtkWidget *group = adw_preferences_group_new();
    g_autofree char *download = g_format_size(andesite_dict_uint(d, "size")), *disk = g_format_size(andesite_dict_uint(d, "installed_size"));
    const char *update = andesite_dict_string(d, "update"), *license = andesite_dict_string(d, "license"), *url = andesite_dict_string(d, "url");
    page_fact(group, "Version", andesite_dict_string(d, "version"));
    if (*update) {
        GtkWidget *row = page_fact(group, "Update Available", update);
        gtk_widget_add_css_class(row, "accent");
    }
    if (!installed && (!p->file || andesite_dict_uint(d, "size")))
        page_fact(group, "Download", download);
    page_fact(group, "Space on Disk", disk);
    if (andesite_dict_uint(d, "packages") > 1) {
        g_autofree char *others = g_strdup_printf("%u", (guint)andesite_dict_uint(d, "packages") - 1);
        page_fact(group, "Other Packages It Needs", others);
    }
    if (*license)
        page_fact(group, "Licence", license);
    if (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://")) {
        GtkWidget *row = page_fact(group, "Website", url);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("adw-external-link-symbolic"));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
        g_object_set_data_full(G_OBJECT(row), "url", g_strdup(url), g_free);
        g_signal_connect(row, "activated", G_CALLBACK(on_link), NULL);
    }
    if (app || p->file)
        page_fact(group, "Package", p->package);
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

/* What "quarry info" (NAME = VALUE) or "quarry-debian info" (NAME, a tab, VALUE) printed. */
GVariant *parse_facts(const char *out, const char *between, char **package)
{
    GVariantDict d;
    g_autoptr(GPtrArray) needs = g_ptr_array_new();
    g_auto(GStrv) lines = g_strsplit(out, "\n", -1);
    g_variant_dict_init(&d, NULL);
    g_variant_dict_insert(&d, "installed", "b", FALSE);
    for (char **l = lines; *l; l++) {
        static const char *const texts[] = { "version", "summary", "url", "license", "source", "problem", "kind", "icon", NULL };
        char *v = strstr(*l, between);
        if (!v)
            continue;
        *v = 0;
        v += strlen(between);
        if (g_str_equal(*l, "name")) {
            g_free(*package);
            *package = g_strdup(v);
        } else if (*v && (g_str_equal(*l, "size") || g_str_equal(*l, "disk")))
            g_variant_dict_insert(&d, "installed_size", "t", g_ascii_strtoull(v, NULL, 10));
        else if (g_str_equal(*l, "download"))
            g_variant_dict_insert(&d, "size", "t", g_ascii_strtoull(v, NULL, 10));
        else if (g_str_equal(*l, "packages"))
            g_variant_dict_insert(&d, "packages", "t", g_ascii_strtoull(v, NULL, 10));
        else if (g_str_equal(*l, "installed"))
            g_variant_dict_insert(&d, "installed", "b", *v != 0);
        else if (g_str_equal(*l, "depend"))
            g_ptr_array_add(needs, v);
        else if (g_strv_contains(texts, *l) && g_utf8_validate(v, -1, NULL))
            g_variant_dict_insert(&d, *l, "s", v);
    }
    g_variant_dict_insert_value(&d, "depends", g_variant_new_strv((const char *const *)needs->pdata, needs->len));
    return g_variant_ref_sink(g_variant_dict_end(&d));
}

static void on_inspected(GObject *source, GAsyncResult *result, gpointer data);

static void on_details(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Page *p = data;
    g_autoptr(GVariant) d = reply ? g_variant_get_child_value(reply, 0) : NULL;
    const char *names[] = { p->package, NULL };
    /* The system service knows only the packages that are here, not all that could be had. */
    if (foreign_package(p->package) && !(d && andesite_dict_bool(d, "installed")) && foreign_on() &&
        foreign_run("quarry-debian", "info", names, p->cancel, on_inspected, p, NULL))
        return;
    g_clear_pointer(&p->details, g_variant_unref);
    g_clear_pointer(&p->error, g_free);
    if (d)
        p->details = g_steal_pointer(&d);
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
    if (g_str_has_prefix(package, "appimage-"))
        return appimage_page_new(NULL, package, ask_remove);
    Page *p = g_new0(Page, 1);
    App *app = store_app_of(package);
    p->package = g_strdup(package);
    p->ask_remove = ask_remove;
    AdwNavigationPage *page = page_new(p, app ? app->name : package);
    store_watch(p->box, reload, p);
    return page;
}

/* --- a .qpk or .deb file: quarry or quarry-debian reads it, as the person who opened it --- */

static void on_inspected(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autofree char *out = NULL, *err = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &out, &err, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Page *p = data;
    gboolean foreign = p->file ? p->kind == FILE_DEB : TRUE;
    g_clear_pointer(&p->details, g_variant_unref);
    g_clear_pointer(&p->error, g_free);
    if (!ok || !g_subprocess_get_successful(G_SUBPROCESS(source))) {
        const char *mark = foreign ? "quarry-debian: " : "error: ", *text = err ? strstr(err, mark) : NULL;
        p->error = g_strchomp(g_strdup(text ? text + strlen(mark) : foreign && err && *err ? err : "The file is damaged or not a package."));
        fill(p);
        return;
    }
    p->details = parse_facts(out, foreign ? "\t" : " = ", &p->package);
    if (!p->package)
        p->package = g_strdup("");
    fill(p);
}

static void inspect(Page *p)
{
    const char *names[] = { p->file, NULL };
    g_autoptr(GError) error = NULL;
    p->need_foreign = p->kind == FILE_DEB && !foreign_apps();
    if (p->need_foreign) {
        fill(p);
        return;
    }
    if (p->kind == FILE_DEB)
        foreign_run("quarry-debian", "info", names, p->cancel, on_inspected, p, &error);
    else {
        g_autoptr(GSubprocess) q = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, &error,
                                                    "quarry", "--porcelain", "info", "--", p->file, NULL);
        if (q)
            g_subprocess_communicate_utf8_async(q, NULL, p->cancel, on_inspected, p);
    }
    if (error)
        p->error = g_strdup(error->message);
    fill(p);
}

static void on_file_job(gpointer data) /* after a successful installation show the real thing */
{
    Page *p = data;
    if (!p->file) { /* installed by now; the list of packages can come after the end of the job */
        reload(p);
        return;
    }
    if (p->need_foreign) {
        inspect(p); /* it may be turned on now */
        return;
    }
    if (p->package && *p->package && store_job(p->package)) {
        p->installing = TRUE;
        fill(p);
        return;
    }
    if (!p->installing) {
        if (p->details)
            fill(p);
        return;
    }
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
    FileKind kind = file_kind(path);
    if (kind == FILE_APPIMAGE)
        return appimage_page_new(path, NULL, FALSE);
    Page *p = g_new0(Page, 1);
    g_autofree char *base = g_path_get_basename(path);
    p->file = g_strdup(path);
    p->kind = kind;
    p->cancel = g_cancellable_new();
    p->need_foreign = kind == FILE_DEB;
    AdwNavigationPage *page = page_new(p, base);
    if (!p->need_foreign)
        inspect(p);
    store_watch(p->box, on_file_job, p);
    return page;
}
