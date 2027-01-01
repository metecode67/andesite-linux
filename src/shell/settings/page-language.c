#include "settings.h"

static const char *const locales[] = {
    "C.UTF-8", "en_US.UTF-8", "en_GB.UTF-8", "ar_SA.UTF-8", "bg_BG.UTF-8", "ca_ES.UTF-8", "cs_CZ.UTF-8", "da_DK.UTF-8", "de_AT.UTF-8", "de_CH.UTF-8", "de_DE.UTF-8",
    "el_GR.UTF-8", "es_AR.UTF-8", "es_ES.UTF-8", "es_MX.UTF-8", "et_EE.UTF-8", "fa_IR.UTF-8", "fi_FI.UTF-8", "fr_CA.UTF-8", "fr_CH.UTF-8", "fr_FR.UTF-8",
    "ga_IE.UTF-8", "he_IL.UTF-8", "hi_IN.UTF-8", "hr_HR.UTF-8", "hu_HU.UTF-8", "id_ID.UTF-8", "is_IS.UTF-8", "it_IT.UTF-8", "ja_JP.UTF-8", "ka_GE.UTF-8",
    "ko_KR.UTF-8", "lt_LT.UTF-8", "lv_LV.UTF-8",
    "nb_NO.UTF-8", "nl_BE.UTF-8", "nl_NL.UTF-8", "pl_PL.UTF-8", "pt_BR.UTF-8", "pt_PT.UTF-8", "ro_RO.UTF-8", "ru_RU.UTF-8", "sk_SK.UTF-8", "sl_SI.UTF-8",
    "sr_RS.UTF-8", "sv_SE.UTF-8", "th_TH.UTF-8", "tr_TR.UTF-8", "uk_UA.UTF-8", "vi_VN.UTF-8", "zh_CN.UTF-8", "zh_TW.UTF-8",
};
static const char *const names[] = {
    "System default (C.UTF-8)", "English (United States)", "English (United Kingdom)", "العربية", "Български", "Català", "Čeština", "Dansk", "Deutsch (Österreich)", "Deutsch (Schweiz)", "Deutsch (Deutschland)",
    "Ελληνικά", "Español (Argentina)", "Español (España)", "Español (México)", "Eesti", "فارسی", "Suomi", "Français (Canada)", "Français (Suisse)", "Français (France)",
    "Gaeilge", "עברית", "हिन्दी", "Hrvatski", "Magyar", "Bahasa Indonesia", "Íslenska", "Italiano", "日本語", "ქართული", "한국어", "Lietuvių", "Latviešu",
    "Norsk bokmål", "Nederlands (België)", "Nederlands (Nederland)", "Polski", "Português (Brasil)", "Português (Portugal)", "Română", "Русский", "Slovenčina", "Slovenščina",
    "Српски", "Svenska", "ไทย", "Türkçe", "Українська", "Tiếng Việt", "简体中文", "繁體中文",
};
G_STATIC_ASSERT(G_N_ELEMENTS(locales) == G_N_ELEMENTS(names));

static void update(gpointer row)
{
    g_autofree char *now = andesite_get_string("Locale", "Language", "C.UTF-8");
    guint selected = GTK_INVALID_LIST_POSITION;
    for (guint i = 0; i < G_N_ELEMENTS(locales); i++)
        if (g_str_equal(locales[i], now)) {
            selected = i;
            break;
        }
    if (selected == GTK_INVALID_LIST_POSITION && (!g_strcmp0(now, "C") || !g_strcmp0(now, "POSIX")))
        selected = 0;
    g_object_set_data(row, "updating", GINT_TO_POINTER(1));
    adw_combo_row_set_selected(row, selected);
    if (selected == GTK_INVALID_LIST_POSITION) {
        g_autofree char *subtitle = g_strdup_printf("Current locale: %s", now);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    } else {
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), NULL);
    }
    g_object_set_data(row, "updating", NULL);
}

static void cancel_unref(gpointer data)
{
    GCancellable *cancel = data;
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
}

static void on_called(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    GWeakRef *weak = data;
    g_autoptr(GtkWidget) row = g_weak_ref_get(weak);
    g_weak_ref_clear(weak);
    g_free(weak);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!row || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    g_autofree char *text = andesite_error_text(error);
    if (reply)
        andesite_toast(row, "Log out and in again to use it everywhere");
    else if (text)
        andesite_toast(row, "%s", text);
    update(row);
}

static void on_language(AdwComboRow *row, GParamSpec *pspec, gpointer data)
{
    (void)pspec; (void)data;
    guint i = adw_combo_row_get_selected(row);
    if (g_object_get_data(G_OBJECT(row), "updating") || i >= G_N_ELEMENTS(locales))
        return;
    /* A newer choice supersedes the pending request; closing the row cancels it. */
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(row), "language-cancel", cancel, cancel_unref);
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, G_OBJECT(row));
    andesite_call("Locale", "SetLanguage", g_variant_new("(s)", locales[i]), "Change the language of the system", cancel, on_called, weak);
}

static void on_keyboard_called(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    GWeakRef *weak = data;
    g_autoptr(GtkWidget) row = g_weak_ref_get(weak);
    g_weak_ref_clear(weak);
    g_free(weak);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!row)
        return;
    g_object_set_data(G_OBJECT(row), "keyboard-busy", NULL);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    if (!reply) {
        g_autofree char *text = andesite_error_text(error);
        if (text)
            andesite_toast(row, "%s", text);
    }
}

static void on_keyboard(GtkWidget *row, gpointer data)
{
    (void)data;
    if (g_object_get_data(G_OBJECT(row), "keyboard-busy"))
        return; /* the authenticated request is still pending */
    g_auto(GStrv) layouts = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    g_autoptr(GString) l = g_string_new(NULL);
    g_autoptr(GString) v = g_string_new(NULL);
    if (!layouts[0]) {
        andesite_toast(row, "It already is");
        return;
    }
    for (int i = 0; layouts[i]; i++) { /* "us(intl)" -> layout us, variant intl */
        const char *paren = strchr(layouts[i], '(');
        g_string_append_printf(l, "%s%.*s", i ? "," : "", paren ? (int)(paren - layouts[i]) : (int)strlen(layouts[i]), layouts[i]);
        g_string_append_printf(v, "%s%.*s", i ? "," : "", paren ? (int)strcspn(paren + 1, ")") : 0, paren ? paren + 1 : "");
    }
    g_object_set_data(G_OBJECT(row), "keyboard-busy", GINT_TO_POINTER(1));
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(row), "keyboard-cancel", cancel, cancel_unref);
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, G_OBJECT(row));
    andesite_call("Locale", "SetKeyboard", g_variant_new("(ss)", l->str, v->str), "Change the keyboard of the login screen", cancel, on_keyboard_called, weak);
}

GtkWidget *page_language_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, "Programs that are translated use this language, and dates and numbers follow the region. The programs of Andesite itself are in English for now.");
    GtkWidget *row = adw_combo_row_new();
    const char *labels[G_N_ELEMENTS(names) + 1] = { NULL };
    for (guint i = 0; i < G_N_ELEMENTS(names); i++)
        labels[i] = names[i];
    g_autoptr(GtkStringList) model = gtk_string_list_new(labels);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Language and region");
    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
    adw_combo_row_set_expression(ADW_COMBO_ROW(row), gtk_property_expression_new(GTK_TYPE_STRING_OBJECT, NULL, "string"));
    adw_combo_row_set_enable_search(ADW_COMBO_ROW(row), TRUE);
    andesite_watch("Locale", row, update, row);
    g_signal_connect(row, "notify::selected", G_CALLBACK(on_language), NULL);
    adw_preferences_group_add(group, row);

    AdwPreferencesGroup *login = group_new(page, "Login screen", NULL);
    row_button(login, "Use my keyboard layouts there too", "Also for new accounts and the text console", G_CALLBACK(on_keyboard), NULL);
    return GTK_WIDGET(page);
}
