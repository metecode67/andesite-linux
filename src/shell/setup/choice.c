/* A searchable single-choice list. */
#include "setup.h"
#include <glib/gi18n.h>

typedef struct {
	Flow *flow;
	ChosenFunc chosen;
	const char *const *titles, *const *details;
	GtkCustomFilter *filter;
	GtkSingleSelection *sel;
	GtkWidget *view, *search;
	char **terms;
	gboolean quiet;
	guint scroll_id;
} Choice;

/* GLib's search semantics: all folded query words must be prefixes of
 * candidate words or of their ASCII alternates. Keep the candidate's
 * tokenization on its model item, so rebuilding a list frees the cache
 * and filtering it does not repeatedly normalize the same strings. */
typedef struct { gsize size; char bytes[]; } SearchWords;

static SearchWords *search_words(const char *text)
{
	g_auto(GStrv) alternates = NULL;
	g_auto(GStrv) words = g_str_tokenize_and_fold(text, NULL, &alternates);
	/* Pack the NUL-terminated words together (including any empty
	 * alternates), retaining just one allocation per model item. */
	char **sets[] = { words, alternates };
	gsize size = 0;
	for (guint i = 0; i < G_N_ELEMENTS(sets); i++)
		for (char **p = sets[i]; *p; p++)
			size += strlen(*p) + 1;
	SearchWords *packed = g_malloc(sizeof(*packed) + size);
	packed->size = size;
	char *next = packed->bytes;
	for (guint i = 0; i < G_N_ELEMENTS(sets); i++)
		for (char **p = sets[i]; *p; p++)
			next = g_stpcpy(next, *p) + 1;
	return packed;
}

static gboolean has_prefix(const SearchWords *words, const char *term)
{
	for (const char *p = words->bytes; p < words->bytes + words->size; p += strlen(p) + 1)
		if (g_str_has_prefix(p, term))
			return TRUE;
	return FALSE;
}

static gboolean match(gpointer item, gpointer data)
{
	Choice *c = data;
	if (!c->terms || !c->terms[0])
		return TRUE;
	SearchWords *words = g_object_get_data(item, "choice-search-words");
	if (!words) {
		guint i = GPOINTER_TO_UINT(g_object_get_data(item, "index"));
		g_autofree char *hay = g_strconcat(c->titles[i], " ", c->details ? c->details[i] : "", NULL);
		for (char *p = hay; *p; p++)
			if (*p == '_')
				*p = ' ';
		words = search_words(hay);
		g_object_set_data_full(item, "choice-search-words", words, g_free);
	}
	for (guint i = 0; c->terms[i]; i++)
		if (!has_prefix(words, c->terms[i]))
			return FALSE;
	return TRUE;
}

static void search_changed(GtkEditable *e, Choice *c)
{
	g_clear_pointer(&c->terms, g_strfreev);
	const char *text = gtk_editable_get_text(e);
	if (*text)
		c->terms = g_str_tokenize_and_fold(text, NULL, NULL);
	gtk_filter_changed(GTK_FILTER(c->filter), GTK_FILTER_CHANGE_DIFFERENT);
}

static void selected(GtkSingleSelection *s, GParamSpec *p, Choice *c)
{
	GObject *item = gtk_single_selection_get_selected_item(s);
	if (item && !c->quiet)
		c->chosen(c->flow, GPOINTER_TO_UINT(g_object_get_data(item, "index")));
}

static void row_setup(GtkSignalListItemFactory *f, GtkListItem *li, Choice *c)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *t = gtk_label_new(NULL), *d = gtk_label_new(NULL);
	gtk_label_set_xalign(GTK_LABEL(t), 0);
	gtk_widget_set_hexpand(t, TRUE);
	gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
	gtk_widget_add_css_class(d, "dim-label");
	gtk_box_append(GTK_BOX(box), t);
	gtk_box_append(GTK_BOX(box), d);
	gtk_list_item_set_child(li, box);
}

static void row_bind(GtkSignalListItemFactory *f, GtkListItem *li, Choice *c)
{
	guint i = GPOINTER_TO_UINT(g_object_get_data(gtk_list_item_get_item(li), "index"));
	GtkWidget *t = gtk_widget_get_first_child(gtk_list_item_get_child(li)), *d = gtk_widget_get_next_sibling(t);
	gtk_label_set_text(GTK_LABEL(t), c->titles[i]);
	gtk_label_set_text(GTK_LABEL(d), c->details ? c->details[i] : "");
	g_autofree char *spoken = g_strjoin(", ", c->titles[i], c->details && *c->details[i] ? c->details[i] : NULL, NULL);
	gtk_list_item_set_accessible_label(li, spoken);
}

static void activated(GtkListView *v, guint pos, Choice *c)
{
	if (gtk_widget_get_sensitive(c->flow->next))
		flow_next(c->flow);
}

static void search_activate(GtkSearchEntry *entry, Choice *c)
{
	GListModel *model = G_LIST_MODEL(c->sel);
	guint pos = gtk_single_selection_get_selected(c->sel);
	if (pos == GTK_INVALID_LIST_POSITION || pos >= g_list_model_get_n_items(model)) {
		if (!g_list_model_get_n_items(model))
			return;
		pos = 0;
	}
	g_autoptr(GObject) item = g_list_model_get_item(model, pos);
	if (!item)
		return;
	gboolean quiet = c->quiet;
	c->quiet = TRUE;
	gtk_single_selection_set_selected(c->sel, pos);
	c->quiet = quiet;
	c->chosen(c->flow, GPOINTER_TO_UINT(g_object_get_data(item, "index")));
	if (c->flow->next && gtk_widget_get_sensitive(c->flow->next))
		flow_next(c->flow);
}

static void choice_free(gpointer p)
{
	Choice *c = p;
	g_clear_handle_id(&c->scroll_id, g_source_remove);
	g_strfreev(c->terms);
	g_free(c);
}

GtkWidget *choice_list(Flow *flow, const char *const *titles, const char *const *details, ChosenFunc chosen)
{
	Choice *c = g_new0(Choice, 1);
	c->flow = flow, c->chosen = chosen, c->titles = titles, c->details = details;
	GListStore *store = g_list_store_new(G_TYPE_OBJECT);
	for (guint i = 0; titles[i]; i++) {
		g_autoptr(GObject) o = g_object_new(G_TYPE_OBJECT, NULL);
		g_object_set_data(o, "index", GUINT_TO_POINTER(i));
		g_list_store_append(store, o);
	}
	c->filter = gtk_custom_filter_new(match, c, NULL);
	c->sel = gtk_single_selection_new(G_LIST_MODEL(gtk_filter_list_model_new(G_LIST_MODEL(store), GTK_FILTER(c->filter))));
	gtk_single_selection_set_autoselect(c->sel, FALSE);
	gtk_single_selection_set_can_unselect(c->sel, TRUE);
	GtkListItemFactory *fac = gtk_signal_list_item_factory_new();
	g_signal_connect(fac, "setup", G_CALLBACK(row_setup), c);
	g_signal_connect(fac, "bind", G_CALLBACK(row_bind), c);
	c->view = gtk_list_view_new(GTK_SELECTION_MODEL(c->sel), fac);
	gtk_widget_add_css_class(c->view, "choice-list");
	g_signal_connect(c->sel, "notify::selected-item", G_CALLBACK(selected), c);
	g_signal_connect(c->view, "activate", G_CALLBACK(activated), c);

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *scroll = gtk_scrolled_window_new();
	c->search = gtk_search_entry_new();
	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(c->search), _("Search"));
	andesite_label(c->search, _("Search"));
	g_signal_connect(c->search, "search-changed", G_CALLBACK(search_changed), c);
	g_signal_connect(c->search, "activate", G_CALLBACK(search_activate), c);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), c->view);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_vexpand(scroll, TRUE);
	gtk_widget_add_css_class(scroll, "card");
	gtk_box_append(GTK_BOX(box), c->search);
	gtk_box_append(GTK_BOX(box), scroll);
	g_object_set_data_full(G_OBJECT(box), "choice", c, choice_free);
	return box;
}

static gboolean scroll_later(gpointer data)
{
	Choice *c = data;
	c->scroll_id = 0;
	guint pos = gtk_single_selection_get_selected(c->sel);
	if (pos != GTK_INVALID_LIST_POSITION)
		gtk_list_view_scroll_to(GTK_LIST_VIEW(c->view), pos, GTK_LIST_SCROLL_NONE, NULL);
	return G_SOURCE_REMOVE;
}

static GObject *choice_item(Choice *c, guint index, guint *pos)
{
	GListModel *model = G_LIST_MODEL(c->sel);
	guint n = g_list_model_get_n_items(model);
	for (guint i = 0; i < n; i++) {
		g_autoptr(GObject) o = g_list_model_get_item(model, i);
		if (GPOINTER_TO_UINT(g_object_get_data(o, "index")) == index) {
			if (pos)
				*pos = i;
			return g_steal_pointer(&o);
		}
	}
	return NULL;
}

static void choice_clear_search(Choice *c)
{
	g_clear_pointer(&c->terms, g_strfreev);
	if (*gtk_editable_get_text(GTK_EDITABLE(c->search)))
		gtk_editable_set_text(GTK_EDITABLE(c->search), "");
	gtk_filter_changed(GTK_FILTER(c->filter), GTK_FILTER_CHANGE_DIFFERENT);
}

void choice_list_select(GtkWidget *box, guint index)
{
	Choice *c = g_object_get_data(G_OBJECT(box), "choice");
	guint pos = GTK_INVALID_LIST_POSITION;
	g_autoptr(GObject) o = choice_item(c, index, &pos);
	gboolean quiet = c->quiet;
	if (!o) {
		c->quiet = TRUE;
		choice_clear_search(c);
		o = choice_item(c, index, &pos);
	}
	if (!o) {
		c->quiet = quiet;
		return;
	}
	c->quiet = TRUE;
	gtk_single_selection_set_selected(c->sel, pos);
	c->quiet = quiet;
	g_clear_handle_id(&c->scroll_id, g_source_remove);
	c->scroll_id = g_timeout_add(60, scroll_later, c);
}
