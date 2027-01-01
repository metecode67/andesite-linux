#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>

char *address_from_input(const char *text, const char *search);
char *address_for_display(const char *uri);
gboolean address_is_web(const char *uri);
char *address_file_name(const char *suggested);
char *address_download_path_available(const char *dir, const char *suggested, GHashTable *taken);

gboolean address_is_web(const char *uri)
{
    static const char *const schemes[] = { "http", "https", "file", "about", "blob", "data", NULL };
    g_autofree char *scheme = g_uri_parse_scheme(uri);
    if (!scheme)
        return FALSE;
    for (char *c = scheme; *c; c++)
        *c = g_ascii_tolower(*c);
    return g_strv_contains(schemes, scheme);
}

static gboolean valid_host(const char *host, gsize len)
{
    /* Labels of letters, digits and hyphens; anything beyond ASCII is left to IDNA. */
    gsize label = 0;
    for (gsize i = 0; i < len; i++) {
        unsigned char c = host[i];
        if (c == '.') {
            if (!label)
                return FALSE;
            label = 0;
        } else if (g_ascii_isalnum(c) || c == '-' || c == '_' || c >= 0x80) {
            label++;
        } else {
            return FALSE;
        }
    }
    return len > 0;
}

/* Default to HTTP only for a local address, never for a DNS name with a
 * similar prefix. Do not look up names while the user is typing. */
static const char *host_scheme(const char *text)
{
    const char *end = text + strcspn(text, "/?#");
    gboolean bracketed = *text == '[';
    const char *start = text + bracketed;
    const char *stop = memchr(start, bracketed ? ']' : ':', end - start);
    if (!stop) {
        if (bracketed)
            return NULL;
        stop = end;
    }
    const char *port = stop + bracketed;
    if (port < end) {
        if (*port != ':' || port + 1 == end)
            return NULL;
        guint value = 0;
        for (const char *p = port + 1; p < end; p++) {
            if (!g_ascii_isdigit(*p))
                return NULL;
            value = value * 10 + (*p - '0');
            if (value > 65535)
                return NULL;
        }
    }
    if (!bracketed && !valid_host(start, stop - start))
        return NULL;
    g_autofree char *name = g_strndup(start, stop - start);
    g_autoptr(GInetAddress) ip = g_inet_address_new_from_string(name);
    if (bracketed && (!ip || g_inet_address_get_family(ip) != G_SOCKET_FAMILY_IPV6))
        return NULL;
    if (ip) {
        gboolean unique_local = bracketed && (g_inet_address_to_bytes(ip)[0] & 0xfe) == 0xfc;
        gboolean local = unique_local || g_inet_address_get_is_loopback(ip) ||
                         g_inet_address_get_is_link_local(ip) || g_inet_address_get_is_site_local(ip);
        return local ? "http://" : "https://";
    }
    if (g_ascii_strcasecmp(name, "localhost") == 0 || g_ascii_strcasecmp(name, "localhost.") == 0)
        return "http://";
    const char *dot = strrchr(name, '.');
    if (!dot)
        return port < end ? "https://" : NULL; /* nas:8080 */
    if (!dot[1])
        return stop - start > 2 ? "https://" : NULL;
    /* A number with a decimal point is not a web address. */
    return dot[2] && !g_ascii_isdigit(dot[1]) ? "https://" : NULL;
}

char *address_from_input(const char *text, const char *search)
{
    g_autofree char *t = g_strstrip(g_strdup(text));
    if (!*t)
        return NULL;
    if (*t == '/' && g_file_test(t, G_FILE_TEST_EXISTS))
        return g_filename_to_uri(t, NULL, NULL);
    if (!strpbrk(t, " \t\n")) {
        g_autofree char *scheme = g_uri_parse_scheme(t);
        /* javascript: typed or pasted is how people are tricked; it becomes a search. */
        if (scheme && address_is_web(t) && (strstr(t, "://") || g_ascii_strcasecmp(scheme, "about") == 0))
            return g_strdup(t);
        const char *prefix = host_scheme(t);
        if (prefix)
            return g_strconcat(prefix, t, NULL);
    }
    g_autofree char *query = g_uri_escape_string(t, NULL, FALSE);
    const char *slot = strstr(search, "%s");
    return slot ? g_strdup_printf("%.*s%s%s", (int)(slot - search), search, query, slot + 2) : g_strconcat(search, query, NULL);
}

char *address_for_display(const char *uri)
{
    if (!uri || g_str_equal(uri, "about:blank"))
        return g_strdup("");
    /* Decode only what is harmless to read; never spaces, controls or characters that change direction. */
    g_autoptr(GString) out = g_string_new(NULL);
    const char *start = g_str_has_prefix(uri, "https://") ? uri + 8 : uri;
    g_autofree char *decoded = g_uri_unescape_string(start, "%/?#[]@!$&'()*+,;=: \"<>");
    g_autofree char *valid = NULL;
    const char *source;
    if (decoded && g_utf8_validate(decoded, -1, NULL))
        source = decoded;
    else if (g_utf8_validate(start, -1, NULL))
        source = start;
    else {
        /* g_utf8_next_char() assumes valid UTF-8; a truncated sequence at the end would read past the NUL. */
        valid = g_utf8_make_valid(start, -1);
        source = valid;
    }
    for (const char *p = source; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (!g_unichar_isprint(c) || g_unichar_isspace(c) || g_unichar_type(c) == G_UNICODE_FORMAT || g_unichar_iszerowidth(c)) {
            char bytes[6];
            int n = g_unichar_to_utf8(c, bytes);
            for (int i = 0; i < n; i++)
                g_string_append_printf(out, "%%%02X", (unsigned char)bytes[i]);
        } else {
            g_string_append_unichar(out, c);
        }
    }
    if (start != uri && out->len && out->str[out->len - 1] == '/' && strchr(out->str, '/') == out->str + out->len - 1)
        g_string_truncate(out, out->len - 1);
    return g_string_free(g_steal_pointer(&out), FALSE);
}

char *address_download_path(const char *dir, const char *suggested)
{
    return address_download_path_available(dir, suggested, NULL);
}

/* Like address_download_path(), but also skips paths already promised to another
 * download in `taken` (a set of owned strings), before its file exists on disk. */
static char *find_download_path(const char *dir, const char *suggested, GHashTable *taken, GCancellable *cancel)
{
    g_autofree char *name = address_file_name(suggested);
    const char *dot = strrchr(name, '.');
    size_t stem = dot && dot != name ? (size_t)(dot - name) : strlen(name);
    for (unsigned n = 1; !g_cancellable_is_cancelled(cancel); n++) {
        g_autofree char *candidate = n == 1 ? g_strdup(name) : g_strdup_printf("%.*s (%u)%s", (int)stem, name, n, name + stem);
        char *path = g_build_filename(dir, candidate, NULL);
        /* A dangling symlink is still a name that is taken; following it would fail or overwrite its target. */
        if ((!taken || !g_hash_table_contains(taken, path)) &&
            !g_file_test(path, G_FILE_TEST_EXISTS) && !g_cancellable_is_cancelled(cancel) &&
            !g_file_test(path, G_FILE_TEST_IS_SYMLINK))
            return path;
        g_free(path);
    }
    return NULL;
}

char *address_download_path_available(const char *dir, const char *suggested, GHashTable *taken)
{
    return find_download_path(dir, suggested, taken, NULL);
}

typedef struct {
    char *dir, *suggested;
    GHashTable *taken;
} DownloadLookup;

static void download_lookup_free(gpointer data)
{
    DownloadLookup *lookup = data;
    g_free(lookup->dir);
    g_free(lookup->suggested);
    g_clear_pointer(&lookup->taken, g_hash_table_unref);
    g_free(lookup);
}

static void download_lookup_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    DownloadLookup *lookup = data;
    if (g_task_return_error_if_cancelled(task))
        return;
    /* A cold g_get_user_special_dir() reads user-dirs.dirs from the home
     * directory too. Resolve it on this worker, not in decide-destination. */
    if (!lookup->dir) {
        const char *special = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
        lookup->dir = special ? g_strdup(special) : g_build_filename(g_get_home_dir(), "Downloads", NULL);
        if (g_task_return_error_if_cancelled(task))
            return;
    }
    g_mkdir_with_parents(lookup->dir, 0755);
    char *path = find_download_path(lookup->dir, lookup->suggested, lookup->taken, cancellable);
    if (g_task_return_error_if_cancelled(task)) {
        g_free(path);
        return;
    }
    g_task_return_pointer(task, path, g_free);
}

void address_download_path_async(const char *dir, const char *suggested, GHashTable *taken,
                                 GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    DownloadLookup *lookup = g_new0(DownloadLookup, 1);
    lookup->dir = g_strdup(dir);
    lookup->suggested = g_strdup(suggested);
    if (taken) {
        lookup->taken = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        GHashTableIter iter;
        gpointer key;
        g_hash_table_iter_init(&iter, taken);
        while (g_hash_table_iter_next(&iter, &key, NULL))
            g_hash_table_add(lookup->taken, g_strdup(key));
    }
    GTask *task = g_task_new(NULL, cancellable, callback, user_data);
    g_task_set_task_data(task, lookup, download_lookup_free);
    if (cancellable)
        g_task_set_return_on_cancel(task, TRUE);
    g_task_run_in_thread(task, download_lookup_thread);
    g_object_unref(task);
}

char *address_download_path_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

char *address_file_name(const char *suggested)
{
    enum { LIMIT = 180, EXT_MAX = 20 };
    g_autofree char *valid = g_utf8_make_valid(suggested ? suggested : "", -1);
    const char *slash = strrchr(valid, '/');
    g_autoptr(GString) out = g_string_new(NULL);
    /* Keep enough room to see an extension after sanitizing; the final name is at most LIMIT bytes. */
    for (const char *p = slash ? slash + 1 : valid; *p && out->len < 4096; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isprint(c) && c != '\\' && c != ':' && c != '|' && g_unichar_type(c) != G_UNICODE_FORMAT)
            g_string_append_unichar(out, c);
        else
            g_string_append_c(out, '_');
    }
    /* No hidden files, and nothing that means "this" or "parent". */
    while (out->len && (out->str[0] == '.' || out->str[0] == ' '))
        g_string_erase(out, 0, 1);
    if (!out->len)
        return g_strdup("download");
    if (out->len > LIMIT) {
        const char *dot = strrchr(out->str, '.');
        size_t ext = dot && dot != out->str ? strlen(dot) : 0;
        if (ext > 0 && ext <= EXT_MAX) {
            /* Long names keep a short extension so the file still opens in the right program. */
            g_autofree char *suffix = g_strdup(dot);
            size_t cut = LIMIT - ext;
            while (cut > 0 && ((unsigned char)out->str[cut] & 0xC0) == 0x80)
                cut--;
            g_string_truncate(out, cut);
            g_string_append(out, suffix);
        } else {
            size_t cut = LIMIT;
            while (cut > 0 && ((unsigned char)out->str[cut] & 0xC0) == 0x80)
                cut--;
            g_string_truncate(out, cut);
        }
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}
