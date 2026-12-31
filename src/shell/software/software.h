/* Software: find, install, update and remove apps. */
#pragma once
#include <andesite.h>

/* --- store.c: what andesited knows, kept current --- */

typedef struct {
    char *package, *id, *name, *summary, *icon, *version;
    char **categories;
    gboolean installed;
    guint64 size;
} App;

GPtrArray *store_apps(void);                 /* App *, by name; valid until the next change */
App *store_app_of(const char *package);      /* the first app of a package, or NULL */
gboolean store_ready(void);
/* Call fn now and after every change, until `lifetime` is finalized. */
void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data);

/* A running operation on a package, or on everything with "*". NULL when there is none. */
AndesiteJob *store_job(const char *package);
/* Start one: method is Install, Remove, Upgrade, or Refresh with packages NULL. */
void store_start(GtkWidget *widget, const char *method, const char *const *packages, const char *key, const char *reason);
/* Deliver completion only to the initiating widget (if it still exists).
 * The store notifies its watches after the callback. */
typedef void (*StoreDone)(GtkWidget *widget, gboolean ok);
void store_start_with_result(GtkWidget *widget, const char *method, const char *const *packages,
                             const char *key, const char *reason, StoreDone done);

typedef struct { const char *id, *title, *icon; const char *match[6]; } Category;
extern const Category categories[]; /* ends with a NULL id */
gboolean app_in_category(const App *app, const Category *c);

/* --- widgets --- */

GtkWidget *app_icon(const char *icon, int size); /* a theme name or a file */
GtkWidget *app_grid(GPtrArray *apps);            /* cards; takes the array, not the apps */
GtkWidget *page_scroller(GtkWidget *child, int width);
GtkWidget *page_heading(const char *text);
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
AdwNavigationPage *file_page_new(const char *path); /* a .qpk file */

/* --- main.c --- */

void show_details(const char *package);
void push_page(AdwNavigationPage *page);
