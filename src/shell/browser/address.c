#include <gio/gio.h>
#include <string.h>

char *address_from_input(const char *text, const char *search);
char *address_for_display(const char *uri);
gboolean address_is_web(const char *uri);
char *address_file_name(const char *suggested);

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

/* "example.org/x", "localhost:8000", "192.168.0.1", "[::1]" but not "3.14" or "node.js tutorial". */
static gboolean looks_like_host(const char *text)
{
    gsize len = strcspn(text, "/?#");
    if (*text == '[')
        return memchr(text, ']', len) != NULL;
    const char *at = memchr(text, '@', len);
    if (at)
        return FALSE;
    const char *colon = memchr(text, ':', len);
    gsize host = colon ? (gsize)(colon - text) : len;
    if (colon) {
        const char *p = colon + 1;
        if (p == text + len)
            return FALSE;
        for (; p < text + len; p++)
            if (!g_ascii_isdigit(*p))
                return FALSE;
    }
    if (!valid_host(text, host))
        return FALSE;
    g_autofree char *name = g_strndup(text, host);
    if (g_ascii_strcasecmp(name, "localhost") == 0 || g_hostname_is_ip_address(name))
        return TRUE;
    const char *dot = strrchr(name, '.');
    if (dot && !dot[1]) /* "example.org." */
        return host > 2;
    /* The last label has a letter: a number with a point is no address. */
    return (dot && strlen(dot + 1) >= 2 && !g_ascii_isdigit(dot[1])) || (colon && !dot);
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
        if (looks_like_host(t)) {
            gboolean local = g_str_has_prefix(t, "localhost") || g_str_has_prefix(t, "127.") || g_str_has_prefix(t, "[") || g_str_has_prefix(t, "192.168.") ||
                             g_str_has_prefix(t, "10.");
            return g_strconcat(local ? "http://" : "https://", t, NULL);
        }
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
    const char *source = decoded && g_utf8_validate(decoded, -1, NULL) ? decoded : start;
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

char *address_file_name(const char *suggested)
{
    g_autofree char *valid = g_utf8_make_valid(suggested ? suggested : "", -1);
    const char *slash = strrchr(valid, '/');
    g_autoptr(GString) out = g_string_new(NULL);
    for (const char *p = slash ? slash + 1 : valid; *p && out->len < 180; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_isprint(c) && c != '\\' && c != ':' && c != '|' && g_unichar_type(c) != G_UNICODE_FORMAT)
            g_string_append_unichar(out, c);
        else
            g_string_append_c(out, '_');
    }
    /* No hidden files, and nothing that means "this" or "parent". */
    while (out->len && (out->str[0] == '.' || out->str[0] == ' '))
        g_string_erase(out, 0, 1);
    return out->len ? g_string_free(g_steal_pointer(&out), FALSE) : g_strdup("download");
}
