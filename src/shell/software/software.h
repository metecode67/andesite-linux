/* Software: find, install, update and remove apps. */
#pragma once
#include <andesite.h>

/* --- store.c: what andesited knows, kept current --- */

typedef struct {
    char *package, *id, *name, *summary, *icon, *version;
    char **categories;
    gboolean installed, foreign; /* foreign: from another distribution */
    guint64 size;
} App;
void app_free(gpointer app);

GPtrArray *store_apps(void);                 /* App *, by name; valid until the next change */
App *store_app_of(const char *package);      /* the first app of a package, or NULL */
App *store_app_for(const char *package, const char *id); /* exact app when id is set; never fall back */
gboolean store_ready(void);
/* Call fn now and after every change, until `lifetime` is finalized. */
void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data);

/* A running operation on a package, or on everything with "*". NULL when there is none. */
AndesiteJob *store_job(const char *package);
/* If an operation for key has finished since it was last read, consume its
 * result, store it in *ok when non-NULL, and return TRUE. */
gboolean store_take_result(const char *key, gboolean *ok);
/* Start one: method is Install, Remove, Upgrade, or Refresh with packages NULL. */
void store_start(GtkWidget *widget, const char *method, const char *const *packages, const char *key, const char *reason);

void store_merge(void); /* foreign_apps() has changed */

/* --- foreign.c: programs from another distribution, if that is turned on --- */

gboolean foreign_package(const char *package); /* by its name */
gboolean foreign_on(void);
const char *foreign_title(void);               /* such as "Debian 13" */
GPtrArray *foreign_apps(void);                 /* App *; NULL when there is no list */
gboolean foreign_from_file(const char *package);
void foreign_load(void);
GPtrArray *foreign_images(void);               /* App *, AppImages in Start; NULL when there are none */
void foreign_images_changed(void);
/* PROGRAM --porcelain ACTION -- WORDS; done gets what g_subprocess_communicate_utf8_async gives. */
gboolean foreign_run(const char *program, const char *action, const char *const *words, GCancellable *cancel, GAsyncReadyCallback done, gpointer data, GError **error);
GtkWidget *foreign_group(void);                /* says whether it is on, and turns it on */

typedef struct { const char *id, *title, *icon; const char *match[6]; } Category;
extern const Category categories[]; /* ends with a NULL id */
gboolean app_in_category(const App *app, const Category *c);

/* --- widgets --- */

GtkWidget *app_icon(const char *icon, int size); /* a theme name or a file */
GtkWidget *app_grid(GPtrArray *apps);            /* cards; takes the array, not the apps */
GtkWidget *page_scroller(GtkWidget *child, int width);
GtkWidget *page_heading(const char *text);
GtkWidget *page_header(const char *icon, const char *name, const char *summary, GtkWidget *buttons, GtkWidget *state);
void page_button(GtkWidget *buttons, const char *label, const char *css, GCallback fn, gpointer data);
void page_note(GtkWidget *box, const char *icon, const char *css, const char *title, const char *text);
GtkWidget *page_fact(GtkWidget *group, const char *title, const char *value);
GVariant *parse_facts(const char *out, const char *between, char **package); /* details.c */
void widget_clear(GtkWidget *box);               /* remove all children of a GtkBox */
/* "Cancel" and a bar that follow store_job(key); hidden when there is none. */
GtkWidget *job_bar_new(const char *key);

/* --- pages --- */

GtkWidget *explore_new(void);
GtkWidget *installed_new(void);
GtkWidget *updates_new(void);
GtkWidget *search_new(void);
void search_set_text(GtkWidget *page, const char *text);
AdwNavigationPage *category_page_new(const Category *c);
AdwNavigationPage *details_page_new(const char *package, gboolean ask_remove);
AdwNavigationPage *details_page_for_app(const char *package, const char *id, gboolean ask_remove);
AdwNavigationPage *file_page_new(const char *path); /* a .qpk or .deb file */
AdwNavigationPage *appimage_page_new(const char *file, const char *package, gboolean ask_remove); /* one of the two */

/* --- main.c --- */

void show_details(const char *package);
void show_app_details(const char *package, const char *id);
void push_page(AdwNavigationPage *page);
