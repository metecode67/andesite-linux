/* Shared by the first-start assistant and the graphical installer: a window that
 * leads through pages, and the pages both have. */
#pragma once
#include <andesite.h>

G_BEGIN_DECLS

typedef struct {
	char *language;                 /* de_DE.UTF-8 */
	char *layout, *variant, *keymap; /* XKB layout and variant, console keymap */
	char *timezone;
	char *full_name, *user, *password, *hostname;
	gboolean autologin;
	char *scheme, *accent, *style; /* values of the settings color-scheme, accent and desktop-style */
	/* installer */
	char *disk, *disk_title, *passphrase;
	gboolean encrypt;
} Answers;

typedef struct _Flow Flow;
typedef void (*FlowFunc)(Flow *flow);

typedef struct {
	const char *id, *icon, *title, *lead;
	GtkWidget *(*build)(Flow *flow);
	FlowFunc enter;                 /* the page is shown; may be NULL */
	gboolean (*leave)(Flow *flow);  /* Next was pressed; FALSE stays. May be NULL */
	const char *next;               /* label of the button; NULL: "Next"; "": no buttons */
	gboolean destructive;
	gboolean no_back;
	gboolean block_close;           /* keep the window open while this page works */
} FlowPage;

struct _Flow {
	GtkWindow *window;
	GtkWidget *stack, *title, *lead, *image, *next, *back, *dots, *buttons, *head;
	const FlowPage *pages;
	guint n, at;
	Answers a;
	gboolean assistant; /* first start, on the login screen's terminal */
	GCancellable *cancel;
	gpointer priv;
};

Flow *flow_new(GtkApplication *app, const FlowPage *pages, guint n, gboolean assistant);
void  flow_go(Flow *flow, guint page);
void  flow_next(Flow *flow);
void  flow_set_ready(Flow *flow, gboolean ready);
gboolean flow_close_request(GtkWindow *window, Flow *flow);
void  flow_alert(Flow *flow, const char *title, const char *text);

/* Pages. */
GtkWidget *page_language(Flow *flow);
GtkWidget *page_keyboard(Flow *flow);
void       page_keyboard_enter(Flow *flow);
GtkWidget *page_timezone(Flow *flow);
void       page_timezone_enter(Flow *flow);
GtkWidget *page_account(Flow *flow);
void       page_account_enter(Flow *flow);
gboolean   page_account_leave(Flow *flow);
GtkWidget *page_look(Flow *flow);

/* A searchable list of strings; `chosen` gets the index into the list. */
typedef void (*ChosenFunc)(Flow *flow, guint index);
GtkWidget *choice_list(Flow *flow, const char *const *titles, const char *const *details, ChosenFunc chosen);
void       choice_list_select(GtkWidget *list, guint index);

/* Load the style of these programs. */
void setup_init_style(void);

G_END_DECLS
