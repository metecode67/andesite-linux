/* Double-clicking an install button must not start the same operation twice
 * while the service has not answered the first request. */
#include "store.c"
#include <stdio.h>
#include <stdarg.h>

static int calls;
static GAsyncReadyCallback callbacks[4];
static gpointer datas[4];

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    (void)iface; (void)method; (void)reason; (void)cancellable;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    if (calls < 4) {
        callbacks[calls] = callback;
        datas[calls] = user_data;
    }
    calls++;
}
GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    if (error)
        *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "failed");
    return NULL;
}
void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime, AndesiteSignalFunc fn, gpointer user_data)
{ (void)iface; (void)signal; (void)lifetime; (void)fn; (void)user_data; }
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{ (void)iface; (void)lifetime; (void)fn; (void)user_data; }
gboolean andesite_system_available(void) { return TRUE; }
AndesiteJob *andesite_job_new(const char *object_path) { (void)object_path; return NULL; }
double andesite_job_get_percent(AndesiteJob *self) { (void)self; return -1; }
const char *andesite_job_get_message(AndesiteJob *self) { (void)self; return ""; }
const char *andesite_job_get_state(AndesiteJob *self) { (void)self; return ""; }
gboolean andesite_job_is_finished(AndesiteJob *self) { (void)self; return TRUE; }
void andesite_job_cancel(AndesiteJob *self) { (void)self; }
const char *andesite_dict_string(GVariant *dict, const char *key) { (void)dict; (void)key; return ""; }
gboolean andesite_dict_bool(GVariant *dict, const char *key) { (void)dict; (void)key; return FALSE; }
guint64 andesite_dict_uint(GVariant *dict, const char *key) { (void)dict; (void)key; return 0; }
char **andesite_dict_strv(GVariant *dict, const char *key) { (void)dict; (void)key; return g_new0(char *, 1); }
void andesite_toast(GtkWidget *widget, const char *format, ...) { (void)widget; (void)format; }
void andesite_describe(gpointer widget, const char *text) { (void)widget; (void)text; }
char *andesite_error_text(const GError *error) { (void)error; return NULL; }
GPtrArray *foreign_apps(void) { return NULL; }
GPtrArray *foreign_images(void) { return NULL; }
gboolean foreign_package(const char *package) { (void)package; return FALSE; }
const char *foreign_title(void) { return "Debian"; }
void foreign_load(void) {}
void show_details(const char *package) { (void)package; }

int main(void)
{
    GObject *widget = g_object_new(G_TYPE_OBJECT, NULL);
    store_start((GtkWidget *)widget, "Install", NULL, "demo", "Install demo");
    store_start((GtkWidget *)widget, "Install", NULL, "demo", "Install demo");
    if (calls != 1) {
        g_printerr("expected 1 request while pending, got %d\n", calls);
        return 1;
    }
    callbacks[0](NULL, NULL, datas[0]);
    store_start((GtkWidget *)widget, "Install", NULL, "demo", "Install demo");
    if (calls != 2) {
        g_printerr("expected a retry after failure to send a request, got %d\n", calls);
        return 1;
    }
    callbacks[1](NULL, NULL, datas[1]);
    g_object_unref(widget);
    g_print("ok\n");
    return 0;
}
