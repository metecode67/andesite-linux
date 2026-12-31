#include "settings.h"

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

static void on_toggled(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) row = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (text)
        andesite_toast(row, "%s", text);
    GtkWidget *page = gtk_widget_get_ancestor(row, ADW_TYPE_PREFERENCES_PAGE);
    if (!reply && page)
        reload(NULL, page);
}

static void on_admin(AdwSwitchRow *row, GParamSpec *pspec, gpointer data)
{
    andesite_call("Users", "SetAdmin", g_variant_new("(sb)", g_object_get_data(G_OBJECT(row), "name"), adw_switch_row_get_active(row)), "Change who is an administrator", NULL, on_toggled, g_object_ref(row));
}

static void on_autologin(AdwSwitchRow *row, GParamSpec *pspec, gpointer data)
{
    andesite_call("Users", "SetAutologin", g_variant_new("(s)", adw_switch_row_get_active(row) ? g_object_get_data(G_OBJECT(row), "name") : ""), "Change automatic login", NULL, on_toggled, g_object_ref(row));
}

static void on_rename(AdwEntryRow *row, gpointer data)
{
    gboolean own = g_str_equal(g_object_get_data(G_OBJECT(row), "name"), g_get_user_name());
    andesite_run(GTK_WIDGET(row), "Users", "SetFullName", g_variant_new("(ss)", g_object_get_data(G_OBJECT(row), "name"), gtk_editable_get_text(GTK_EDITABLE(row))), own ? NULL : "Change another account");
}

typedef struct { GtkWidget *widget; char *name; } Picture;

static void on_picture_file(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autofree Picture *p = data;
    g_autoptr(GtkWidget) widget = p->widget;
    g_autofree char *name = p->name;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    g_autofree char *path = file ? g_file_get_path(file) : NULL;
    g_autoptr(GError) error = NULL;
    if (!path)
        return;
    /* A square from the middle, 256 pixels wide */
    g_autoptr(GdkPixbuf) picture = gdk_pixbuf_new_from_file(path, &error);
    if (!picture) {
        andesite_toast(widget, "This picture cannot be read");
        return;
    }
    g_autoptr(GdkPixbuf) upright = gdk_pixbuf_apply_embedded_orientation(picture);
    int w = gdk_pixbuf_get_width(upright), h = gdk_pixbuf_get_height(upright), side = MIN(w, h);
    g_autoptr(GdkPixbuf) square = gdk_pixbuf_new_subpixbuf(upright, (w - side) / 2, (h - side) / 2, side, side);
    g_autoptr(GdkPixbuf) small = gdk_pixbuf_scale_simple(square, 256, 256, GDK_INTERP_BILINEAR);
    g_autofree char *png = NULL;
    gsize size;
    if (small && gdk_pixbuf_save_to_buffer(small, &png, &size, "png", &error, NULL))
        andesite_run(widget, "Users", "SetIcon", g_variant_new("(s@ay)", name, g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE, png, size, 1)),
                     g_str_equal(name, g_get_user_name()) ? NULL : "Change another account");
}

static void on_picture(GtkWidget *button, gpointer data)
{
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
    Picture *p = g_new0(Picture, 1);
    p->widget = g_object_ref(button);
    p->name = g_strdup(g_object_get_data(G_OBJECT(button), "name"));
    gtk_file_filter_set_name(filter, "Pictures");
    gtk_file_filter_add_mime_type(filter, "image/*");
    gtk_file_dialog_set_default_filter(dialog, filter);
    gtk_file_dialog_open(dialog, GTK_WINDOW(gtk_widget_get_root(button)), NULL, on_picture_file, p);
}

static void name_it(gpointer object, const char *name) { g_object_set_data_full(G_OBJECT(object), "name", g_strdup(name), g_free); }

static void fill(GtkWidget *owner, GVariant *list)
{
    AdwPreferencesGroup *group = g_object_get_data(G_OBJECT(owner), "group");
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
        g_autoptr(GdkTexture) texture = *icon ? gdk_texture_new_from_filename(icon, NULL) : NULL;
        if (texture)
            adw_avatar_set_custom_image(ADW_AVATAR(avatar), GDK_PAINTABLE(texture));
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
