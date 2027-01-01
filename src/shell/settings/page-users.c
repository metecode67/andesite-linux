#include "settings.h"
#include <glib/gstdio.h>
#include <png.h>
#include <string.h>
#include <sys/stat.h>

static gboolean live(void) { return andesite_get_bool("Host", "Live", FALSE); }

static void on_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) widget = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    AdwDialog *dialog = g_object_get_data(G_OBJECT(widget), "dialog");
    if (text)
        andesite_toast(widget, "%s", text);
    gtk_widget_set_sensitive(widget, TRUE);
    if (reply && dialog)
        adw_dialog_close(dialog);
}

static GtkWidget *field(AdwPreferencesGroup *group, const char *title, gboolean secret)
{
    GtkWidget *row = secret ? adw_password_entry_row_new() : adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_preferences_group_add(group, row);
    return row;
}

static const char *text_of(gpointer dialog, const char *key) { return gtk_editable_get_text(g_object_get_data(G_OBJECT(dialog), key)); }

/* NULL when a new password is fine */
static const char *password_problem(const char *password, const char *again)
{
    if (g_utf8_strlen(password, -1) < 6)
        return "Use at least 6 characters";
    if (!g_str_equal(password, again))
        return "The two passwords are not the same";
    return NULL;
}

/* --- Password --- */

static void on_password_ok(GtkButton *ok, gpointer data)
{
    AdwDialog *dialog = g_object_get_data(G_OBJECT(ok), "dialog");
    const char *problem = password_problem(text_of(dialog, "new"), text_of(dialog, "again"));
    gboolean own = g_object_get_data(G_OBJECT(dialog), "old") != NULL;
    if (problem) {
        andesite_toast(GTK_WIDGET(ok), "%s", problem);
        return;
    }
    gtk_widget_set_sensitive(GTK_WIDGET(ok), FALSE);
    andesite_call("Users", "SetPassword", g_variant_new("(sss)", g_object_get_data(G_OBJECT(dialog), "name"), own ? text_of(dialog, "old") : "", text_of(dialog, "new")),
                  own ? NULL : "Change the password of another account", NULL, on_done, g_object_ref(ok));
}

static void on_password(GtkWidget *row, gpointer data)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, NULL);
    const char *name = g_object_get_data(G_OBJECT(row), "name");
    gboolean own = g_str_equal(name, g_get_user_name()), has = g_object_get_data(G_OBJECT(row), "has-password") != NULL;
    GtkWidget *old = own && has ? field(group, "Current password", TRUE) : NULL;
    GtkWidget *new = field(group, "New password", TRUE), *again = field(group, "New password again", TRUE);
    AdwDialog *dialog = form_dialog("Change password", "Change", GTK_WIDGET(page), G_CALLBACK(on_password_ok), NULL);
    g_object_set_data(G_OBJECT(dialog), "old", old);
    g_object_set_data(G_OBJECT(dialog), "new", new);
    g_object_set_data(G_OBJECT(dialog), "again", again);
    g_object_set_data_full(G_OBJECT(dialog), "name", g_strdup(name), g_free);
    adw_dialog_present(dialog, row);
}

/* --- New account --- */

static void on_full_name(GtkEditable *full, gpointer dialog)
{
    /* "Mara Stone" -> "mara", as long as nobody typed a name */
    GtkEditable *name = g_object_get_data(dialog, "name-row");
    if (g_object_get_data(dialog, "typed"))
        return;
    g_autofree char *ascii = g_str_to_ascii(gtk_editable_get_text(full), NULL), *low = g_ascii_strdown(ascii, -1);
    g_autoptr(GString) s = g_string_new(NULL);
    for (const char *p = low; *p && *p != ' ' && s->len < 31; p++)
        if (g_ascii_isalpha(*p) || (s->len && g_ascii_isdigit(*p)))
            g_string_append_c(s, *p);
    g_object_set_data(dialog, "auto", GINT_TO_POINTER(1));
    gtk_editable_set_text(name, s->str);
    g_object_set_data(dialog, "auto", NULL);
}

static void on_name_typed(GtkEditable *name, gpointer dialog)
{
    if (!g_object_get_data(dialog, "auto"))
        g_object_set_data(dialog, "typed", GINT_TO_POINTER(1));
}

static void on_create_ok(GtkButton *ok, gpointer data)
{
    AdwDialog *dialog = g_object_get_data(G_OBJECT(ok), "dialog");
    const char *name = text_of(dialog, "name-row"), *problem = password_problem(text_of(dialog, "new"), text_of(dialog, "again"));
    if (!g_regex_match_simple("^[a-z_][a-z0-9_-]{0,30}$", name, 0, 0))
        problem = "The account name needs small letters and digits, starting with a letter or _ (at most 31 characters)";
    if (problem) {
        andesite_toast(GTK_WIDGET(ok), "%s", problem);
        return;
    }
    gtk_widget_set_sensitive(GTK_WIDGET(ok), FALSE);
    andesite_call("Users", "CreateUser", g_variant_new("(ssbs)", name, text_of(dialog, "full"), adw_switch_row_get_active(g_object_get_data(G_OBJECT(dialog), "admin")), text_of(dialog, "new")),
                  "Add an account", NULL, on_done, g_object_ref(ok));
}

static void on_add(GtkButton *button, gpointer data)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *who = group_new(page, NULL, NULL), *secret = group_new(page, NULL, NULL), *rights = group_new(page, NULL, NULL);
    GtkWidget *full = field(who, "Full name", FALSE), *name = field(who, "Account name", FALSE);
    GtkWidget *new = field(secret, "Password", TRUE), *again = field(secret, "Password again", TRUE), *admin = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(admin), "Administrator");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(admin), "May install software and change the system");
    adw_preferences_group_add(rights, admin);
    AdwDialog *dialog = form_dialog("New account", "Add", GTK_WIDGET(page), G_CALLBACK(on_create_ok), NULL);
    g_object_set_data(G_OBJECT(dialog), "full", full);
    g_object_set_data(G_OBJECT(dialog), "name-row", name);
    g_object_set_data(G_OBJECT(dialog), "new", new);
    g_object_set_data(G_OBJECT(dialog), "again", again);
    g_object_set_data(G_OBJECT(dialog), "admin", admin);
    g_signal_connect(full, "changed", G_CALLBACK(on_full_name), dialog);
    g_signal_connect(name, "changed", G_CALLBACK(on_name_typed), dialog);
    adw_dialog_present(dialog, GTK_WIDGET(button));
}

/* --- One account --- */

static void on_delete_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!reply) {
        g_autofree char *text = andesite_error_text(error);
        if (text)
            andesite_toast(page, "%s", text);
    }
}

static void on_delete_answer(AdwAlertDialog *dialog, const char *response, gpointer page)
{
    const char *name = g_object_get_data(G_OBJECT(dialog), "name");
    if (g_str_equal(response, "cancel") || !name)
        return;
    andesite_call("Users", "DeleteUser", g_variant_new("(sb)", name, g_str_equal(response, "files")), "Delete an account", NULL, on_delete_done, g_object_ref(page));
}

static void on_delete(GtkWidget *row, gpointer data)
{
    const char *name = g_object_get_data(G_OBJECT(row), "name");
    GtkWidget *page = gtk_widget_get_ancestor(row, ADW_TYPE_PREFERENCES_PAGE);
    if (!name || !page)
        return;
    g_autofree char *title = g_strdup_printf("Delete the account %s?", name);
    AdwDialog *dialog = adw_alert_dialog_new(title, "Its files can stay in /home, or be deleted for good.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", "Cancel", "keep", "Keep files", "files", "Delete files", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "files", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "cancel");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
    /* The account list can reload while the dialog is open; keep the name and
     * the page it reports to independent of the row. */
    g_object_set_data_full(G_OBJECT(dialog), "name", g_strdup(name), g_free);
    g_signal_connect_object(dialog, "response", G_CALLBACK(on_delete_answer), page, 0);
    adw_dialog_present(dialog, row);
}

static void reload(GVariant *params, gpointer page);

typedef struct {
    GWeakRef page;
    gboolean has_page;
} ToggleJob;

static void toggle_job_free(gpointer data)
{
    ToggleJob *job = data;
    if (job->has_page)
        g_weak_ref_clear(&job->page);
    g_free(job);
}

static ToggleJob *toggle_job_new(GtkWidget *row)
{
    ToggleJob *job = g_new0(ToggleJob, 1);
    GtkWidget *page = gtk_widget_get_ancestor(row, ADW_TYPE_PREFERENCES_PAGE);
    if (!page)
        page = (GtkWidget *)gtk_widget_get_root(row);
    if (page) {
        g_weak_ref_init(&job->page, page);
        job->has_page = TRUE;
    }
    return job;
}

static void on_toggled(GObject *source, GAsyncResult *result, gpointer data)
{
    ToggleJob *job = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    g_autoptr(GObject) object = job->has_page ? g_weak_ref_get(&job->page) : NULL;
    GtkWidget *page = object ? GTK_WIDGET(object) : NULL;
    if (text) {
        if (page)
            andesite_toast(page, "%s", text);
        else
            g_message("%s", text);
    }
    if (!reply && page)
        reload(NULL, page);
    toggle_job_free(job);
}

static void on_admin(AdwSwitchRow *row, GParamSpec *pspec, gpointer data)
{
    andesite_call("Users", "SetAdmin", g_variant_new("(sb)", g_object_get_data(G_OBJECT(row), "name"), adw_switch_row_get_active(row)), "Change who is an administrator", NULL, on_toggled, toggle_job_new(GTK_WIDGET(row)));
}

static void on_autologin(AdwSwitchRow *row, GParamSpec *pspec, gpointer data)
{
    andesite_call("Users", "SetAutologin", g_variant_new("(s)", adw_switch_row_get_active(row) ? g_object_get_data(G_OBJECT(row), "name") : ""), "Change automatic login", NULL, on_toggled, toggle_job_new(GTK_WIDGET(row)));
}

static void on_rename(AdwEntryRow *row, gpointer data)
{
    gboolean own = g_str_equal(g_object_get_data(G_OBJECT(row), "name"), g_get_user_name());
    andesite_run(GTK_WIDGET(row), "Users", "SetFullName", g_variant_new("(ss)", g_object_get_data(G_OBJECT(row), "name"), gtk_editable_get_text(GTK_EDITABLE(row))), own ? NULL : "Change another account");
}

#define PICTURE_MAX_BYTES (64LL * 1024 * 1024)
#define PICTURE_MAX_PIXELS (40LL * 1000 * 1000)
#define PICTURE_MAX_EDGE 16384
#define PICTURE_LOAD_SIZE 512
#define PICTURE_SIZE 256
#define AVATAR_MAX_BYTES (2LL * 1024 * 1024)
#define AVATAR_MAX_PIXELS (4LL * 1024 * 1024)
#define AVATAR_MAX_EDGE 2048
#define AVATAR_TEXTURE_SIZE 128

static void cancel_free(gpointer data)
{
    GCancellable *cancel = data;
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
}

/* gdk-pixbuf's PNG loader decodes the whole image even for new_from_file_at_scale().
 * Stream the rows and keep only the downscaled pixels; an 8K PNG then uses a few
 * megabytes in the worker instead of a hundred. */
typedef struct {
    FILE *file;
    png_structp png;
    png_infop info;
    guchar *row;
    guint64 *sums;
    GdkPixbuf *out;
} PngLoad;

static void png_error_cb(png_structp png, png_const_charp message)
{
    (void)message;
    longjmp(png_jmpbuf(png), 1);
}

static void png_warning_cb(png_structp png, png_const_charp message)
{
    (void)png;
    (void)message;
}

static void png_load_free(PngLoad *load)
{
    if (load->out)
        g_object_unref(load->out);
    g_free(load->sums);
    g_free(load->row);
    if (load->png)
        png_destroy_read_struct(&load->png, load->info ? &load->info : NULL, NULL);
    if (load->file)
        fclose(load->file);
    g_free(load);
}

typedef enum { PNG_DONE, PNG_SKIP, PNG_FAIL } PngResult;

/* PNG_DONE: *out is ready. PNG_SKIP: another loader may handle it. PNG_FAIL: error is set. */
static PngResult png_scaled(const char *path, int width, int height, int max_size,
                            GCancellable *cancel, GdkPixbuf **out, GError **error)
{
    FILE *file = g_fopen(path, "rb");
    if (!file)
        return PNG_SKIP;
    guchar signature[8];
    if (fread(signature, 1, sizeof signature, file) != sizeof signature ||
        png_sig_cmp(signature, 0, sizeof signature)) {
        fclose(file);
        return PNG_SKIP;
    }
    rewind(file);

    PngLoad *load = g_new0(PngLoad, 1);
    load->file = file;
    load->png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, png_error_cb, png_warning_cb);
    if (!load->png) {
        png_load_free(load);
        return PNG_SKIP;
    }
    load->info = png_create_info_struct(load->png);
    if (!load->info) {
        png_load_free(load);
        return PNG_SKIP;
    }
    if (setjmp(png_jmpbuf(load->png))) {
        png_load_free(load);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "picture cannot be read");
        return PNG_FAIL;
    }
    png_init_io(load->png, file);
    png_read_info(load->png, load->info);
    if ((int)png_get_image_width(load->png, load->info) != width ||
        (int)png_get_image_height(load->png, load->info) != height) {
        png_load_free(load);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "picture cannot be read");
        return PNG_FAIL;
    }
    if (png_get_interlace_type(load->png, load->info) != PNG_INTERLACE_NONE) {
        png_load_free(load);
        return PNG_SKIP;
    }
    int depth = png_get_bit_depth(load->png, load->info);
    png_byte color = png_get_color_type(load->png, load->info);
    if (color == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(load->png);
    if (color == PNG_COLOR_TYPE_GRAY && depth < 8)
        png_set_expand_gray_1_2_4_to_8(load->png);
    if (png_get_valid(load->png, load->info, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(load->png);
    if (depth == 16)
        png_set_strip_16(load->png);
    if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(load->png);
    png_read_update_info(load->png, load->info);
    int channels = png_get_channels(load->png, load->info);
    png_size_t rowbytes = png_get_rowbytes(load->png, load->info);
    if ((channels != 3 && channels != 4) || rowbytes < (png_size_t)width * channels) {
        png_load_free(load);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "picture cannot be read");
        return PNG_FAIL;
    }
    int out_w, out_h;
    if (width >= height) {
        out_w = max_size;
        out_h = MAX(1, (int)(0.5 + (double)height * max_size / width));
    } else {
        out_h = max_size;
        out_w = MAX(1, (int)(0.5 + (double)width * max_size / height));
    }
    load->out = gdk_pixbuf_new(GDK_COLORSPACE_RGB, channels == 4, 8, out_w, out_h);
    if (!load->out) {
        png_load_free(load);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "picture is too large");
        return PNG_FAIL;
    }
    load->row = g_malloc(rowbytes);
    load->sums = g_new0(guint64, (gsize)out_w * 4);
    int *spans = g_new(int, (gsize)out_w * 2);
    for (int x = 0; x < out_w; x++) {
        spans[2 * x] = (int)((guint64)x * width / out_w);
        spans[2 * x + 1] = (int)((guint64)(x + 1) * width / out_w);
        if (spans[2 * x + 1] <= spans[2 * x])
            spans[2 * x + 1] = spans[2 * x] + 1;
    }
    guchar *pixels = gdk_pixbuf_get_pixels(load->out);
    int stride = gdk_pixbuf_get_rowstride(load->out);
    for (int y = 0; y < out_h; y++) {
        if (g_cancellable_is_cancelled(cancel)) {
            g_free(spans);
            png_load_free(load);
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled");
            return PNG_FAIL;
        }
        int y0 = (int)((guint64)y * height / out_h);
        int y1 = (int)((guint64)(y + 1) * height / out_h);
        memset(load->sums, 0, (gsize)out_w * 4 * sizeof(guint64));
        for (int sy = y0; sy < y1; sy++) {
            png_read_row(load->png, load->row, NULL);
            const guchar *row = load->row;
            for (int x = 0; x < out_w; x++) {
                guint64 red = 0, green = 0, blue = 0, alpha = 0;
                const guchar *p = row + (gsize)spans[2 * x] * channels;
                const guchar *end = row + (gsize)spans[2 * x + 1] * channels;
                if (channels == 4) {
                    for (; p < end; p += 4) {
                        red += p[0]; green += p[1]; blue += p[2]; alpha += p[3];
                    }
                } else {
                    for (; p < end; p += 3) {
                        red += p[0]; green += p[1]; blue += p[2];
                    }
                }
                load->sums[4 * x] += red;
                load->sums[4 * x + 1] += green;
                load->sums[4 * x + 2] += blue;
                load->sums[4 * x + 3] += alpha;
            }
        }
        guchar *dst = pixels + (gsize)y * stride;
        for (int x = 0; x < out_w; x++) {
            guint64 area = (guint64)(spans[2 * x + 1] - spans[2 * x]) * (y1 - y0);
            dst[channels * x] = (load->sums[4 * x] + area / 2) / area;
            dst[channels * x + 1] = (load->sums[4 * x + 1] + area / 2) / area;
            dst[channels * x + 2] = (load->sums[4 * x + 2] + area / 2) / area;
            if (channels == 4)
                dst[channels * x + 3] = (load->sums[4 * x + 3] + area / 2) / area;
        }
    }
    g_free(spans);
    png_read_end(load->png, NULL);
    *out = g_steal_pointer(&load->out);
    png_load_free(load);
    return PNG_DONE;
}

/* Reject special files, huge files and pictures with too many pixels or an excessive edge before decoding. */
static gboolean picture_limits(const char *path, gint64 max_bytes, gint64 max_pixels, int max_edge,
                               int *width, int *height, GError **error)
{
    GStatBuf st;
    if (g_stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "not a regular picture file");
        return FALSE;
    }
    if ((gint64)st.st_size > max_bytes) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "picture is too large");
        return FALSE;
    }
    if (!gdk_pixbuf_get_file_info(path, width, height) || *width <= 0 || *height <= 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "picture cannot be read");
        return FALSE;
    }
    if (*width > max_edge || *height > max_edge || (gint64)*width * *height > max_pixels) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "picture is too large");
        return FALSE;
    }
    return TRUE;
}

static GdkPixbuf *image_load(const char *path, gint64 max_bytes, gint64 max_pixels, int max_edge,
                             int max_size, GCancellable *cancel, GError **error)
{
    int width, height;
    if (!picture_limits(path, max_bytes, max_pixels, max_edge, &width, &height, error))
        return NULL;
    if (g_cancellable_set_error_if_cancelled(cancel, error))
        return NULL;
    if (width > max_size || height > max_size) {
        GdkPixbuf *scaled = NULL;
        PngResult r = png_scaled(path, width, height, max_size, cancel, &scaled, error);
        if (r == PNG_DONE)
            return scaled;
        if (r == PNG_FAIL)
            return NULL;
    }
    return gdk_pixbuf_new_from_file_at_scale(path, max_size, max_size, TRUE, error);
}

static GdkPixbuf *upright(GdkPixbuf *picture)
{
    GdkPixbuf *turned = gdk_pixbuf_apply_embedded_orientation(picture);
    return turned ? turned : g_object_ref(picture);
}

static GdkTexture *texture_of(GdkPixbuf *picture)
{
    g_autoptr(GBytes) bytes = gdk_pixbuf_read_pixel_bytes(picture);
    return gdk_memory_texture_new(gdk_pixbuf_get_width(picture), gdk_pixbuf_get_height(picture),
                                  gdk_pixbuf_get_has_alpha(picture) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8,
                                  bytes, gdk_pixbuf_get_rowstride(picture));
}

typedef struct { GWeakRef page; char *name; GCancellable *cancel; } Picture;

static void picture_free(Picture *p)
{
    if (!p)
        return;
    g_weak_ref_clear(&p->page);
    g_clear_object(&p->cancel);
    g_free(p->name);
    g_free(p);
}
G_DEFINE_AUTOPTR_CLEANUP_FUNC(Picture, picture_free)

typedef struct { GWeakRef page; char *name; char *path; } PictureJob;

static void picture_job_free(gpointer data)
{
    PictureJob *job = data;
    g_weak_ref_clear(&job->page);
    g_free(job->name);
    g_free(job->path);
    g_free(job);
}

static void picture_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    PictureJob *job = data;
    GError *error = NULL;
    g_autoptr(GdkPixbuf) loaded = image_load(job->path, PICTURE_MAX_BYTES, PICTURE_MAX_PIXELS, PICTURE_MAX_EDGE,
                                             PICTURE_LOAD_SIZE, cancel, &error);
    if (!loaded) {
        g_task_return_error(task, error ? error : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "picture cannot be read"));
        return;
    }
    if (g_cancellable_set_error_if_cancelled(cancel, &error)) {
        g_task_return_error(task, error);
        return;
    }
    g_autoptr(GdkPixbuf) turned = upright(loaded);
    int w = gdk_pixbuf_get_width(turned), h = gdk_pixbuf_get_height(turned), side = MIN(w, h);
    g_autoptr(GdkPixbuf) square = gdk_pixbuf_new_subpixbuf(turned, (w - side) / 2, (h - side) / 2, side, side);
    g_autoptr(GdkPixbuf) small = square ? gdk_pixbuf_scale_simple(square, PICTURE_SIZE, PICTURE_SIZE, GDK_INTERP_BILINEAR) : NULL;
    if (!small) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "picture cannot be read");
        return;
    }
    gchar *png = NULL;
    gsize size = 0;
    if (!gdk_pixbuf_save_to_buffer(small, &png, &size, "png", &error, NULL)) {
        g_free(png);
        g_task_return_error(task, error ? error : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "picture cannot be read"));
        return;
    }
    if (g_cancellable_set_error_if_cancelled(cancel, &error)) {
        g_free(png);
        g_task_return_error(task, error);
        return;
    }
    g_task_return_pointer(task, g_bytes_new_take(png, size), (GDestroyNotify)g_bytes_unref);
}

static void on_picture_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    PictureJob *job = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) png = g_task_propagate_pointer(task, &error);
    if (g_cancellable_is_cancelled(g_task_get_cancellable(task)) ||
        g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    g_autoptr(GObject) object = g_weak_ref_get(&job->page);
    if (!object || !gtk_widget_get_root(GTK_WIDGET(object)))
        return;
    GtkWidget *page = GTK_WIDGET(object);
    if (!png) {
        andesite_toast(page, "This picture cannot be read");
        return;
    }
    gsize size;
    const void *bytes = g_bytes_get_data(png, &size);
    andesite_run(page, "Users", "SetIcon",
                 g_variant_new("(s@ay)", job->name, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, bytes, size, 1)),
                 g_str_equal(job->name, g_get_user_name()) ? NULL : "Change another account");
}

static void picture_file_ready(Picture *p, const char *path)
{
    if (!path || g_cancellable_is_cancelled(p->cancel))
        return;
    g_autoptr(GObject) object = g_weak_ref_get(&p->page);
    if (!object || !gtk_widget_get_root(GTK_WIDGET(object)))
        return;
    PictureJob *job = g_new0(PictureJob, 1);
    g_weak_ref_init(&job->page, GTK_WIDGET(object));
    job->name = g_strdup(p->name);
    job->path = g_strdup(path);
    GTask *task = g_task_new(NULL, p->cancel, on_picture_ready, NULL);
    g_task_set_task_data(task, job, picture_job_free);
    g_task_run_in_thread(task, picture_thread);
    g_object_unref(task);
}

static void on_picture_file(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(Picture) p = data;
    if (g_cancellable_is_cancelled(p->cancel))
        return;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    picture_file_ready(p, path);
}

static void on_picture(GtkWidget *button, gpointer data)
{
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
    GtkRoot *root = gtk_widget_get_root(button);
    if (!root)
        return;
    GtkWidget *page = gtk_widget_get_ancestor(button, ADW_TYPE_PREFERENCES_PAGE);
    if (!page)
        page = GTK_WIDGET(root);
    Picture *p = g_new0(Picture, 1);
    g_weak_ref_init(&p->page, page);
    p->name = g_strdup(g_object_get_data(G_OBJECT(button), "name"));
    p->cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(page), "picture-cancel", g_object_ref(p->cancel), cancel_free);
    gtk_file_filter_set_name(filter, "Pictures");
    gtk_file_filter_add_mime_type(filter, "image/*");
    gtk_file_dialog_set_default_filter(dialog, filter);
    gtk_file_dialog_open(dialog, GTK_WINDOW(root), p->cancel, on_picture_file, p);
}

typedef struct { GtkWidget *avatar; char *path; } AvatarJob;

static void avatar_job_free(gpointer data)
{
    AvatarJob *job = data;
    g_clear_object(&job->avatar);
    g_free(job->path);
    g_free(job);
}

static void avatar_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    AvatarJob *job = data;
    GError *error = NULL;
    g_autoptr(GdkPixbuf) loaded = image_load(job->path, AVATAR_MAX_BYTES, AVATAR_MAX_PIXELS, AVATAR_MAX_EDGE,
                                             AVATAR_TEXTURE_SIZE, cancel, &error);
    if (!loaded) {
        g_task_return_error(task, error ? error : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "avatar cannot be read"));
        return;
    }
    if (g_cancellable_set_error_if_cancelled(cancel, &error)) {
        g_task_return_error(task, error);
        return;
    }
    g_autoptr(GdkPixbuf) turned = upright(loaded);
    g_task_return_pointer(task, g_steal_pointer(&turned), g_object_unref);
}

static void on_avatar_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    AvatarJob *job = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    g_autoptr(GdkPixbuf) picture = g_task_propagate_pointer(task, &error);
    if (!picture || g_cancellable_is_cancelled(g_task_get_cancellable(task)) || !gtk_widget_get_root(job->avatar))
        return;
    g_autoptr(GdkTexture) texture = texture_of(picture);
    if (texture)
        adw_avatar_set_custom_image(ADW_AVATAR(job->avatar), GDK_PAINTABLE(texture));
}

static void name_it(gpointer object, const char *name) { g_object_set_data_full(G_OBJECT(object), "name", g_strdup(name), g_free); }

static void fill(GtkWidget *owner, GVariant *list)
{
    AdwPreferencesGroup *group = g_object_get_data(G_OBJECT(owner), "group");
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(owner), "avatar-cancel", cancel, cancel_free);
    guint admins = 0;
    group_clear(group);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        admins += andesite_dict_bool(v, "admin");
    }
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        const char *name = andesite_dict_string(v, "name"), *full = andesite_dict_string(v, "full_name"), *icon = andesite_dict_string(v, "icon");
        gboolean own = g_str_equal(name, g_get_user_name()), admin = andesite_dict_bool(v, "admin");
        GtkWidget *row = adw_expander_row_new(), *avatar = adw_avatar_new(40, *full ? full : name, TRUE), *picture = gtk_button_new();
        g_autofree char *subtitle = g_strdup_printf("%s%s%s", name, admin ? " · Administrator" : "", own ? " · You" : "");
        if (*icon) {
            AvatarJob *job = g_new0(AvatarJob, 1);
            job->avatar = g_object_ref(avatar);
            job->path = g_strdup(icon);
            GTask *task = g_task_new(NULL, cancel, on_avatar_ready, NULL);
            g_task_set_task_data(task, job, avatar_job_free);
            g_task_run_in_thread(task, avatar_thread);
            g_object_unref(task);
        }
        gtk_button_set_child(GTK_BUTTON(picture), avatar);
        gtk_widget_add_css_class(picture, "flat");
        gtk_widget_add_css_class(picture, "circular");
        gtk_widget_set_valign(picture, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(picture, "Choose a picture");
        name_it(picture, name);
        g_signal_connect(picture, "clicked", G_CALLBACK(on_picture), NULL);
        adw_expander_row_add_prefix(ADW_EXPANDER_ROW(row), picture);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), *full ? full : name);
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(row), subtitle);
        andesite_label(row, *full ? full : name);
        andesite_describe(row, subtitle);
        adw_expander_row_set_expanded(ADW_EXPANDER_ROW(row), own);

        GtkWidget *rename = adw_entry_row_new(), *password = row_button(NULL, "Change password", NULL, G_CALLBACK(on_password), NULL);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(rename), "Full name");
        gtk_editable_set_text(GTK_EDITABLE(rename), full);
        adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(rename), TRUE);
        name_it(rename, name);
        g_signal_connect(rename, "apply", G_CALLBACK(on_rename), NULL);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(row), rename);
        name_it(password, name);
        g_object_set_data(G_OBJECT(password), "has-password", GINT_TO_POINTER(andesite_dict_bool(v, "has_password")));
        adw_expander_row_add_row(ADW_EXPANDER_ROW(row), password);

        GtkWidget *is_admin = adw_switch_row_new(), *autologin = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(is_admin), "Administrator");
        adw_switch_row_set_active(ADW_SWITCH_ROW(is_admin), admin);
        gtk_widget_set_sensitive(is_admin, !admin || admins > 1); /* someone has to be one */
        name_it(is_admin, name);
        g_signal_connect(is_admin, "notify::active", G_CALLBACK(on_admin), NULL);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(row), is_admin);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(autologin), "Log in automatically");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(autologin), "Anyone who turns on this device gets to these files");
        adw_switch_row_set_active(ADW_SWITCH_ROW(autologin), andesite_dict_bool(v, "autologin"));
        name_it(autologin, name);
        g_signal_connect(autologin, "notify::active", G_CALLBACK(on_autologin), NULL);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(row), autologin);
        if (!own) {
            GtkWidget *delete = adw_action_row_new();
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(delete), "Delete account…");
            gtk_widget_add_css_class(delete, "error");
            gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(delete), TRUE);
            name_it(delete, name);
            g_signal_connect(delete, "activated", G_CALLBACK(on_delete), NULL);
            adw_expander_row_add_row(ADW_EXPANDER_ROW(row), delete);
        }
        group_track(group, row);
    }
}

static void reload(GVariant *params, gpointer page) { load_list(page, "Users", "ListUsers", fill); }

GtkWidget *page_users_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, live() ? "Accounts made here are gone after a restart; the installer creates lasting ones." : NULL);
    GtkWidget *add = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(add), adw_button_content_new());
    adw_button_content_set_icon_name(ADW_BUTTON_CONTENT(gtk_button_get_child(GTK_BUTTON(add))), "list-add-symbolic");
    adw_button_content_set_label(ADW_BUTTON_CONTENT(gtk_button_get_child(GTK_BUTTON(add))), "Add account");
    gtk_widget_set_valign(add, GTK_ALIGN_CENTER);
    g_signal_connect(add, "clicked", G_CALLBACK(on_add), NULL);
    adw_preferences_group_set_title(group, "Accounts");
    adw_preferences_group_set_header_suffix(group, add);
    g_object_set_data(G_OBJECT(page), "group", group);
    andesite_on_signal("Users", "UsersChanged", page, reload, page);
    reload(NULL, page);
    return GTK_WIDGET(page);
}
