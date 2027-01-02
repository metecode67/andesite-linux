/* Programs from another distribution: the package quarry-debian. Its command reads the list of
 * programs, as the person who uses Software. The list comes when Software is first open. */
#include "software.h"
#include <glib/gstdio.h>

#define PACKAGE "quarry-debian"

static GPtrArray *programs, *images; /* NULL until there is a list */
static char *title;
static gint64 read_at = -1; /* the catalogue's time when it was last read */
static gboolean reading;
/* An image list request is superseded by any later one; only its generation
 * may replace the images array or notify stores. */
static guint images_generation;
static GCancellable *images_cancel;
typedef struct { guint generation; } ImageList;

static const char *catalogue(void)
{
    const char *test = g_getenv("ANDESITE_TEST_CATALOGUE");
    return test ? test : "/var/cache/quarry-debian/catalogue.db";
}

gboolean foreign_package(const char *package) { return g_str_has_prefix(package, "debian-"); }
const char *foreign_title(void) { return title ? title : "Debian"; }
GPtrArray *foreign_apps(void) { return programs; }

gboolean foreign_on(void)
{
    g_autofree char *path = g_find_program_in_path(PACKAGE);
    return path != NULL;
}

/* Whether somebody installed it from a .deb file. quarry-debian wrote that into the package. */
gboolean foreign_from_file(const char *package)
{
    g_autofree char *path = g_build_filename("/var/lib/quarry/installed", package, "info", NULL), *info = NULL;
    return g_file_get_contents(path, &info, NULL, NULL) && strstr(info, "\norigin = file\n");
}

static void quit(GCancellable *cancel, gpointer process) { g_subprocess_force_exit(process); }

typedef struct { GAsyncReadyCallback done; gpointer data; GCancellable *cancel; gulong handler; } Run;

static void on_run(GObject *source, GAsyncResult *result, gpointer data)
{
    Run *r = data;
    if (r->cancel)
        g_cancellable_disconnect(r->cancel, r->handler);
    r->done(source, result, r->data);
    g_clear_object(&r->cancel);
    g_free(r);
}

gboolean foreign_run(const char *program, const char *action, const char *const *words, GCancellable *cancel, GAsyncReadyCallback done, gpointer data, GError **error)
{
    g_autoptr(GPtrArray) argv = g_ptr_array_new();
    g_ptr_array_add(argv, (gpointer)program);
    g_ptr_array_add(argv, "--porcelain");
    g_ptr_array_add(argv, (gpointer)action);
    if (words)
        g_ptr_array_add(argv, "--");
    for (; words && *words; words++)
        g_ptr_array_add(argv, (gpointer)*words);
    g_ptr_array_add(argv, NULL);
    g_autoptr(GSubprocess) p = g_subprocess_newv((const char *const *)argv->pdata, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, error);
    if (!p)
        return FALSE;
    Run *r = g_new0(Run, 1);
    r->done = done;
    r->data = data;
    if (cancel) {
        r->cancel = g_object_ref(cancel);
        r->handler = g_cancellable_connect(cancel, G_CALLBACK(quit), g_object_ref(p), g_object_unref);
    }
    g_subprocess_communicate_utf8_async(p, NULL, cancel, on_run, r);
    return TRUE;
}

/* Lines of "app", package, desktop file, name, summary, categories, icon[, version, size]. */
static GPtrArray *parse_apps(char *out, gboolean images)
{
    GPtrArray *list = g_ptr_array_new_with_free_func(app_free);
    for (char *line = out, *next; line && *line; line = next) {
        if ((next = strchr(line, '\n')))
            *next++ = 0;
        g_auto(GStrv) f = g_strsplit(line, "\t", -1);
        guint n = g_strv_length(f);
        if (n == 2 && g_str_equal(f[0], "source")) {
            g_free(title);
            title = g_strdup(f[1]);
        } else if (n == (images ? 9 : 7) && g_str_equal(f[0], "app")) {
            App *a = g_new0(App, 1);
            a->package = g_strdup(f[1]);
            a->id = g_strdup(f[2]);
            a->name = g_strdup(f[3]);
            a->summary = g_strdup(f[4]);
            a->categories = g_strsplit(f[5], ";", -1);
            a->icon = g_strdup(f[6]);
            a->version = g_strdup(images ? f[7] : "");
            a->size = images ? g_ascii_strtoull(f[8], NULL, 10) : 0;
            a->installed = images;
            a->foreign = !images;
            g_ptr_array_add(list, a);
        }
    }
    return list;
}

static void on_list(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autofree ImageList *request = data;
    g_autofree char *out = NULL;
    gboolean is_images = request != NULL;
    if (!is_images)
        reading = FALSE;
    gboolean complete = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &out, NULL, NULL);
    if (is_images) {
        if (request->generation != images_generation)
            return;
        g_clear_object(&images_cancel);
    }
    if (!complete || !g_subprocess_get_successful(G_SUBPROCESS(source)))
        return;
    GPtrArray **list = is_images ? &images : &programs;
    GPtrArray *old = *list;
    *list = parse_apps(out, is_images);
    store_merge();
    if (old)
        g_ptr_array_unref(old);
}

GPtrArray *foreign_images(void) { return images; }

static void cancel_images(void)
{
    if (images_cancel) {
        g_cancellable_cancel(images_cancel);
        g_clear_object(&images_cancel);
    }
}

void foreign_images_changed(void)
{
    guint generation = ++images_generation;
    cancel_images();
    if (!foreign_on())
        return;
    ImageList *request = g_new0(ImageList, 1);
    request->generation = generation;
    GCancellable *cancel = g_cancellable_new();
    if (!foreign_run("andesite-appimage", "list", NULL, cancel, on_list, request, NULL)) {
        g_object_unref(cancel);
        g_free(request);
        return;
    }
    images_cancel = cancel;
}

/* Reads the list if it is new. Called when the window opens and when packages have changed. */
void foreign_load(void)
{
    GStatBuf st;
    gint64 now = g_stat(catalogue(), &st) ? 0 : st.st_mtime;
    if (!foreign_on()) {
        read_at = -1;
        images_generation++;
        cancel_images();
        g_clear_pointer(&programs, g_ptr_array_unref);
        g_clear_pointer(&images, g_ptr_array_unref);
        return;
    }
    if (!images)
        foreign_images_changed();
    if (now != read_at && !reading) {
        read_at = now;
        reading = foreign_run(PACKAGE, "apps", NULL, NULL, on_list, NULL, NULL);
    }
}

/* Nobody should have to ask for the first list. On the live system it would fill the memory. */
static void get_first(gpointer window)
{
    static gboolean done;
    g_autofree char *network = andesite_get_string("Network", "State", "");
    if (done || programs || !store_ready() || !foreign_on() || g_file_test(catalogue(), G_FILE_TEST_EXISTS) ||
        andesite_get_bool("Host", "Live", TRUE) || !g_str_equal(network, "online"))
        return;
    done = TRUE;
    store_start(window, "Refresh", NULL, "refresh", "Get the list of programs");
}

void foreign_watch(GtkWidget *window)
{
    store_watch(window, get_first, window);
    andesite_watch("Network", window, get_first, window); /* it may come later */
}

/* --- turning it on: install the package, then get the list --- */

static gboolean turning_on;

static void go_on(gpointer data)
{
    gboolean ok = FALSE;
    if (!turning_on || store_job(PACKAGE) || !store_take_result(PACKAGE, &ok))
        return;
    turning_on = FALSE;
    if (ok)
        store_start(data, "Refresh", NULL, "refresh", "Get the list of programs");
}

static void on_turn_on(GtkButton *button, gpointer data)
{
    static gboolean watching;
    const char *names[] = { PACKAGE, NULL };
    GtkWidget *window = GTK_WIDGET(gtk_widget_get_root(GTK_WIDGET(button)));
    if (!watching)
        store_watch(window, go_on, window);
    watching = TRUE;
    turning_on = TRUE;
    store_start(window, "Install", names, PACKAGE, "Turn on programs from Debian");
}

static void on_about(GtkWidget *row, gpointer data) { show_details(PACKAGE); }

/* One row that says whether these programs are here, and turns them on. */
GtkWidget *foreign_group(void)
{
    GtkWidget *group = adw_preferences_group_new(), *row = adw_action_row_new(), *button = NULL;
    g_autofree char *name = g_strdup_printf("Programs from %s", title ? title : "Debian"), *text = NULL;
    gboolean on = foreign_on();
    if (!on) {
        text = g_strdup("Thousands more programs, made for another system. They open from Start and get their updates here, like all others.");
        button = gtk_button_new_with_label("Turn On");
        g_signal_connect(button, "clicked", G_CALLBACK(on_turn_on), NULL);
    } else if (!programs) {
        text = g_strdup("The list of programs is not here yet.");
        button = gtk_button_new_with_label("Load List");
        gtk_actionable_set_action_name(GTK_ACTIONABLE(button), "app.refresh");
    } else {
        text = g_strdup_printf("%u programs are in the categories above and in search.", programs->len);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
        g_signal_connect(row, "activated", G_CALLBACK(on_about), NULL);
    }
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("package-x-generic"));
    if (button) {
        gboolean busy = store_job(PACKAGE) || (on && store_job("refresh"));
        gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
        gtk_widget_set_visible(button, !busy);
        andesite_describe(button, name);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
    }
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(box), group);
    gtk_box_append(GTK_BOX(box), job_bar_new(PACKAGE));
    if (on && !programs)
        gtk_box_append(GTK_BOX(box), job_bar_new("refresh"));
    return box;
}
