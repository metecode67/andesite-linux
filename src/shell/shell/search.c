/* One search for everything. Each source reports by itself, so the quick ones do not wait. */
#include "shell.h"

void search_result_free(SearchResult *r)
{
    if (!r)
        return;
    g_free(r->title);
    g_free(r->subtitle);
    g_free(r->target);
    g_clear_object(&r->icon);
    g_free(r);
}

static GPtrArray *results_new(void) { return g_ptr_array_new_with_free_func((GDestroyNotify)search_result_free); }

static SearchResult *result_add(GPtrArray *list, ResultKind kind, const char *title, const char *subtitle,
                                const char *target, GIcon *icon, double score)
{
    SearchResult *r = g_new0(SearchResult, 1);
    r->kind = kind;
    r->title = g_strdup(title);
    r->subtitle = g_strdup(subtitle);
    r->target = g_strdup(target);
    r->icon = icon ? g_object_ref(icon) : NULL;
    r->score = score;
    g_ptr_array_add(list, r);
    return r;
}

static int by_score(gconstpointer a, gconstpointer b)
{
    double x = (*(SearchResult **)a)->score, y = (*(SearchResult **)b)->score;
    return x < y ? 1 : x > y ? -1 : 0;
}

static char *fold(const char *text)
{
    g_autofree char *n = text ? g_utf8_normalize(text, -1, G_NORMALIZE_ALL) : NULL;
    return n ? g_utf8_casefold(n, -1) : g_strdup("");
}

/* How well folded `needle` fits folded `text`: whole, start, start of a word, inside, letters in order. */
static double match(const char *text, const char *needle)
{
    const char *at = strstr(text, needle);
    if (at) {
        if (at == text)
            return text[strlen(needle)] ? 90 : 100;
        return g_unichar_isalnum(g_utf8_get_char(g_utf8_prev_char(at))) ? 50 : 75;
    }
    glong n = g_utf8_strlen(needle, -1);
    if (n < 3)
        return 0;
    for (; *text && *needle; text = g_utf8_next_char(text))
        if (g_utf8_get_char(text) == g_utf8_get_char(needle))
            needle = g_utf8_next_char(needle);
    return *needle ? 0 : 15;
}

static GPtrArray *search_apps(const char *needle)
{
    GPtrArray *out = results_new(), *apps = apps_all();
    for (guint i = 0; i < apps->len; i++) {
        GDesktopAppInfo *a = apps->pdata[i];
        g_autofree char *name = fold(g_app_info_get_display_name(G_APP_INFO(a)));
        g_autofree char *generic = fold(g_desktop_app_info_get_generic_name(a));
        g_autofree char *exe = fold(g_app_info_get_executable(G_APP_INFO(a)));
        double score = match(name, needle);
        score = MAX(score, match(generic, needle) * 0.7);
        score = MAX(score, g_str_has_prefix(exe, needle) ? 60 : 0);
        const char *const *keywords = g_desktop_app_info_get_keywords(a);
        for (int k = 0; keywords && keywords[k]; k++) {
            g_autofree char *word = fold(keywords[k]);
            if (g_str_has_prefix(word, needle))
                score = MAX(score, 55);
        }
        if (score > 0)
            result_add(out, RESULT_APP, g_app_info_get_display_name(G_APP_INFO(a)), g_app_info_get_description(G_APP_INFO(a)),
                       g_app_info_get_id(G_APP_INFO(a)), g_app_info_get_icon(G_APP_INFO(a)), score);
    }
    g_ptr_array_sort(out, by_score);
    if (out->len > 6)
        g_ptr_array_set_size(out, 6);
    return out;
}

/* Every word of the text has to start a word of the entry. */
static gboolean words_match(const char *entry, char **words)
{
    for (char **w = words; *w; w++) {
        const char *at = entry;
        if (!**w)
            continue;
        while ((at = strstr(at, *w)) && at != entry && g_unichar_isalnum(g_utf8_get_char(g_utf8_prev_char(at))))
            at++;
        if (!at)
            return FALSE;
    }
    return TRUE;
}

static GPtrArray *search_settings(const char *needle)
{
    GPtrArray *out = results_new();
    g_auto(GStrv) words = g_strsplit(needle, " ", -1);
    const char *page_title = NULL, *icon = NULL;
    for (const AndesiteSettingsEntry *e = andesite_settings_index(); e->page; e++) {
        if (e->icon) {
            icon = e->icon;
            page_title = e->title;
        }
        g_autofree char *title = fold(e->title);
        g_autofree char *both = g_strconcat(title, " ", e->keywords, NULL);
        g_autofree char *entry = fold(both);
        if (!words_match(entry, words))
            continue;
        g_autoptr(GIcon) i = g_themed_icon_new(icon ? icon : "org.andesite.Settings");
        g_autofree char *where = e->icon ? g_strdup("Settings") : g_strdup_printf("Settings › %s", page_title);
        result_add(out, RESULT_SETTING, e->title, where, e->page, i, words_match(title, words) ? 80 : 40);
    }
    g_ptr_array_sort(out, by_score);
    if (out->len > 4)
        g_ptr_array_set_size(out, 4);
    return out;
}

static GPtrArray *search_calc(const char *text)
{
    GPtrArray *out = results_new();
    double v;
    if (calc_evaluate(text, &v)) {
        char buffer[G_ASCII_DTOSTR_BUF_SIZE];
        g_ascii_formatd(buffer, sizeof buffer, "%.12g", v);
        g_autoptr(GIcon) icon = g_themed_icon_new("org.andesite.Calculator");
        result_add(out, RESULT_CALC, buffer, text, buffer, icon, 200);
    }
    return out;
}

/* --- Files: a walk through the home directory in a thread ------------------ */

typedef struct { char *needle; SearchFunc fn; gpointer data; } FileJob;

static void file_job_free(gpointer p)
{
    FileJob *j = p;
    g_free(j->needle);
    g_free(j);
}

static void walk(GTask *task, GPtrArray *out, GFile *dir, const char *home, const char *needle, int depth, guint *seen)
{
    GCancellable *c = g_task_get_cancellable(task);
    g_autoptr(GFileEnumerator) e = g_file_enumerate_children(dir,
        "standard::name,standard::display-name,standard::type,standard::icon,standard::content-type,standard::is-hidden,time::modified",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, c, NULL);
    GFileInfo *info;
    GFile *child;
    while (e && *seen < 60000 && g_file_enumerator_iterate(e, &info, &child, c, NULL) && info) {
        ++*seen;
        if (g_file_info_get_is_hidden(info))
            continue;
        const char *name = g_file_info_get_display_name(info);
        g_autofree char *folded = fold(name);
        double score = match(folded, needle);
        gboolean folder = g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY;
        if (score >= 50) {
            g_autofree char *path = g_file_get_path(child), *parent = g_path_get_dirname(path);
            g_autofree char *where = g_str_has_prefix(parent, home) ? g_strconcat("~", parent + strlen(home), NULL) : g_strdup(parent);
            /* Among equal names prefer what was changed lately and lies near the top. */
            g_autoptr(GDateTime) changed = g_file_info_get_modification_date_time(info), now = g_date_time_new_now_utc();
            double days = changed ? g_date_time_difference(now, changed) / (double)G_TIME_SPAN_DAY : 1000;
            result_add(out, RESULT_FILE, name, where, path, g_file_info_get_icon(info), score - depth * 2 + 10 / (1 + MAX(days, 0)));
        }
        if (folder && depth < 7)
            walk(task, out, child, home, needle, depth + 1, seen);
    }
}

static void files_thread(GTask *task, gpointer source, gpointer data, GCancellable *c)
{
    FileJob *j = data;
    const char *home = g_get_home_dir();
    g_autoptr(GFile) dir = g_file_new_for_path(home);
    GPtrArray *out = results_new();
    guint seen = 0;
    walk(task, out, dir, home, j->needle, 0, &seen);
    g_ptr_array_sort(out, by_score);
    if (out->len > 5)
        g_ptr_array_set_size(out, 5);
    g_task_return_pointer(task, out, (GDestroyNotify)g_ptr_array_unref);
}

static void files_done(GObject *source, GAsyncResult *result, gpointer data)
{
    FileJob *j = g_task_get_task_data(G_TASK(result));
    g_autoptr(GPtrArray) out = g_task_propagate_pointer(G_TASK(result), NULL);
    if (out)
        j->fn(RESULT_FILE, out, j->data);
}

/* --- Software that is not installed ---------------------------------------- */

typedef struct { char *text; GCancellable *cancellable; SearchFunc fn; gpointer data; } PackageJob;

static void package_job_free(PackageJob *j)
{
    g_free(j->text);
    g_object_unref(j->cancellable);
    g_free(j);
}

static void packages_done(GObject *source, GAsyncResult *result, gpointer data)
{
    PackageJob *j = data;
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    if (!g_cancellable_is_cancelled(j->cancellable)) {
        g_autoptr(GPtrArray) out = results_new();
        if (reply) {
            g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
            g_autoptr(GIcon) icon = g_themed_icon_new("org.andesite.Software");
            for (gsize i = 0; i < g_variant_n_children(list) && out->len < 4; i++) {
                g_autoptr(GVariant) d = g_variant_get_child_value(list, i);
                if (!andesite_dict_bool(d, "installed"))
                    result_add(out, RESULT_PACKAGE, andesite_dict_string(d, "name"), andesite_dict_string(d, "summary"),
                               andesite_dict_string(d, "name"), icon, 10);
            }
        }
        j->fn(RESULT_PACKAGE, out, j->data);
    }
    package_job_free(j);
}

/* Wait until typing pauses before asking the daemon. */
static gboolean packages_start(gpointer data)
{
    PackageJob *j = data;
    if (g_cancellable_is_cancelled(j->cancellable))
        package_job_free(j);
    else
        andesite_call("Packages", "Search", g_variant_new("(s)", j->text), NULL, j->cancellable, packages_done, j);
    return G_SOURCE_REMOVE;
}

void search_run(const char *text, GCancellable *cancellable, SearchFunc fn, gpointer data)
{
    g_autofree char *stripped = g_strstrip(g_strdup(text));
    g_autofree char *needle = fold(stripped);

    g_autoptr(GPtrArray) calc = search_calc(stripped);
    fn(RESULT_CALC, calc, data);
    g_autoptr(GPtrArray) apps = search_apps(needle);
    fn(RESULT_APP, apps, data);
    g_autoptr(GPtrArray) settings = search_settings(needle);
    fn(RESULT_SETTING, settings, data);

    g_auto(GStrv) argv = NULL;
    g_autoptr(GPtrArray) command = results_new();
    if (g_shell_parse_argv(stripped, NULL, &argv, NULL) && argv[0]) {
        g_autofree char *path = g_find_program_in_path(argv[0]);
        if (path && !g_file_test(path, G_FILE_TEST_IS_DIR)) {
            g_autoptr(GIcon) icon = g_themed_icon_new("utilities-terminal-symbolic");
            result_add(command, RESULT_COMMAND, stripped, "Run command", stripped, icon, 5);
        }
    }
    fn(RESULT_COMMAND, command, data);

    if (g_utf8_strlen(needle, -1) < 2)
        return;
    FileJob *f = g_new0(FileJob, 1);
    *f = (FileJob){ g_strdup(needle), fn, data };
    g_autoptr(GTask) task = g_task_new(NULL, cancellable, files_done, NULL);
    g_task_set_task_data(task, f, file_job_free);
    g_task_run_in_thread(task, files_thread);

    PackageJob *p = g_new0(PackageJob, 1);
    *p = (PackageJob){ g_strdup(stripped), g_object_ref(cancellable), fn, data };
    g_timeout_add(250, packages_start, p);
}
