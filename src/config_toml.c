#include "config_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Small dependency-free TOML reader for the config subset mangosnow uses:
 * tables, bare/quoted keys, basic/literal strings, integers, floats, booleans
 * and comments. Unknown options are reported by config_option_set() and
 * ignored, matching the old parser's tolerance for forward-compatible keys. */

static char *trim_left(char *s)
{
    while (*s && isspace((unsigned char)*s))
        s++;
    return s;
}

static void trim_right(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
}

static char *trim(char *s)
{
    s = trim_left(s);
    trim_right(s);
    return s;
}

static bool is_bare_key_char(unsigned char c)
{
    return isalnum(c) || c == '_' || c == '-';
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static bool append_utf8(char *out, size_t cap, size_t *len, uint32_t cp)
{
    char bytes[4];
    size_t n = 0;
    if (cp <= 0x7Fu) {
        bytes[n++] = (char)cp;
    } else if (cp <= 0x7FFu) {
        bytes[n++] = (char)(0xC0u | (cp >> 6));
        bytes[n++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp <= 0xFFFFu) {
        bytes[n++] = (char)(0xE0u | (cp >> 12));
        bytes[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        bytes[n++] = (char)(0x80u | (cp & 0x3Fu));
    } else if (cp <= 0x10FFFFu) {
        bytes[n++] = (char)(0xF0u | (cp >> 18));
        bytes[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        bytes[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        bytes[n++] = (char)(0x80u | (cp & 0x3Fu));
    } else {
        return false;
    }
    if (*len + n + 1 > cap)
        return false;
    memcpy(out + *len, bytes, n);
    *len += n;
    out[*len] = '\0';
    return true;
}

static bool parse_quoted_key(const char **pos, const char *end, char *out, size_t cap)
{
    const char *p = *pos;
    char quote = *p++;
    size_t n = 0;
    while (p < end && *p != quote) {
        char c = *p++;
        if (quote == '"' && c == '\\' && p < end)
            c = *p++;
        if (n + 1 >= cap)
            return false;
        out[n++] = c;
    }
    if (p >= end || *p != quote)
        return false;
    p++;
    out[n] = '\0';
    *pos = p;
    return true;
}

static bool parse_key_part(const char **pos, const char *end, char *out, size_t cap)
{
    const char *p = *pos;
    while (p < end && isspace((unsigned char)*p))
        p++;
    if (p >= end)
        return false;
    if (*p == '"' || *p == '\'') {
        if (!parse_quoted_key(&p, end, out, cap))
            return false;
    } else {
        size_t n = 0;
        while (p < end && is_bare_key_char((unsigned char)*p)) {
            if (n + 1 >= cap)
                return false;
            out[n++] = *p++;
        }
        if (n == 0)
            return false;
        out[n] = '\0';
    }
    while (p < end && isspace((unsigned char)*p))
        p++;
    *pos = p;
    return true;
}

static bool parse_dotted_key(const char **pos, const char *end, char *out, size_t cap)
{
    size_t used = 0;
    out[0] = '\0';
    for (;;) {
        char part[96];
        if (!parse_key_part(pos, end, part, sizeof(part)))
            return false;
        size_t plen = strlen(part);
        if (used > 0) {
            if (used + 1 >= cap)
                return false;
            out[used++] = '.';
        }
        if (used + plen + 1 > cap)
            return false;
        memcpy(out + used, part, plen + 1);
        used += plen;
        const char *p = *pos;
        if (p < end && *p == '.') {
            *pos = p + 1;
            continue;
        }
        return true;
    }
}

static bool parse_basic_string(const char **pos, const char *end, char *out, size_t cap,
                               size_t *len)
{
    const char *p = *pos + 1;
    *len = 0;
    if (cap > 0)
        out[0] = '\0';
    while (p < end) {
        char c = *p++;
        if (c == '"') {
            *pos = p;
            return true;
        }
        if (c == '\\') {
            if (p >= end)
                return false;
            char esc = *p++;
            switch (esc) {
            case 'b':
                c = '\b';
                break;
            case 't':
                c = '\t';
                break;
            case 'n':
                c = '\n';
                break;
            case 'f':
                c = '\f';
                break;
            case 'r':
                c = '\r';
                break;
            case '"':
                c = '"';
                break;
            case '\\':
                c = '\\';
                break;
            case 'u':
            case 'U': {
                int digits = esc == 'u' ? 4 : 8;
                if (end - p < digits)
                    return false;
                uint32_t cp = 0;
                for (int i = 0; i < digits; i++) {
                    int v = hex_value(p[i]);
                    if (v < 0)
                        return false;
                    cp = (cp << 4) | (uint32_t)v;
                }
                p += digits;
                if (!append_utf8(out, cap, len, cp))
                    return false;
                continue;
            }
            default:
                return false;
            }
        }
        if (*len + 1 >= cap)
            return false;
        out[(*len)++] = c;
        out[*len] = '\0';
    }
    return false;
}

static bool parse_literal_string(const char **pos, const char *end, char *out, size_t cap,
                                 size_t *len)
{
    const char *p = *pos + 1;
    *len = 0;
    if (cap > 0)
        out[0] = '\0';
    while (p < end) {
        char c = *p++;
        if (c == '\'') {
            *pos = p;
            return true;
        }
        if (*len + 1 >= cap)
            return false;
        out[(*len)++] = c;
        out[*len] = '\0';
    }
    return false;
}

static bool is_bare_value_token(const char *s)
{
    if (strcmp(s, "true") == 0 || strcmp(s, "false") == 0 ||
        strcmp(s, "inf") == 0 || strcmp(s, "+inf") == 0 || strcmp(s, "-inf") == 0 ||
        strcmp(s, "nan") == 0 || strcmp(s, "+nan") == 0 || strcmp(s, "-nan") == 0)
        return true;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isdigit(c) || c == '+' || c == '-' || c == '.' || c == 'e' || c == 'E' ||
              c == 'x' || c == 'o' || c == 'b' || c == '_' ||
              (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    }
    return *s != '\0';
}

static bool parse_toml_value(const char **pos, const char *end, char *out, size_t cap)
{
    const char *p = *pos;
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    if (p >= end)
        return false;

    if (*p == '"' || *p == '\'') {
        size_t len = 0;
        bool ok = *p == '"' ? parse_basic_string(&p, end, out, cap, &len)
                            : parse_literal_string(&p, end, out, cap, &len);
        if (!ok)
            return false;
        *pos = p;
        return true;
    }

    const char *start = p;
    while (p < end && *p != '#' && !isspace((unsigned char)*p))
        p++;
    size_t n = (size_t)(p - start);
    if (n == 0 || n >= cap)
        return false;
    memcpy(out, start, n);
    out[n] = '\0';
    if (!is_bare_value_token(out))
        return false;
    *pos = p;
    return true;
}

static bool trailing_ok(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    return p == end || *p == '#';
}

bool config_parse_toml_stream(Config *cfg, const char *path, FILE *file, bool strict)
{
    char *line = NULL;
    size_t cap = 0;
    char table[64] = "";
    char where[1100];
    int line_no = 0;
    bool valid = true;

    for (;;) {
        ssize_t got = getline(&line, &cap, file);
        if (got < 0)
            break;
        line_no++;
        size_t len = (size_t)got;
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        const char *end = line + len;
        char *text = trim_left(line);
        if (*text == '\0' || *text == '#')
            continue;

        if (*text == '[') {
            if (text[1] == '[') {
                fprintf(stderr, "mangosnow: %s:%d: array tables are not supported\n",
                        path, line_no);
                valid = false;
                continue;
            }
            char *close = strchr(text + 1, ']');
            if (!close) {
                fprintf(stderr, "mangosnow: %s:%d: unterminated table header\n", path, line_no);
                valid = false;
                continue;
            }
            if (!trailing_ok(close + 1, end)) {
                fprintf(stderr, "mangosnow: %s:%d: unexpected text after table header\n",
                        path, line_no);
                valid = false;
                continue;
            }
            *close = '\0';
            char *name = trim(text + 1);
            if (*name == '\0' || strlen(name) >= sizeof(table)) {
                fprintf(stderr, "mangosnow: %s:%d: invalid table name\n", path, line_no);
                valid = false;
                continue;
            }
            const char *kp = name;
            const char *kend = name + strlen(name);
            char parsed[64];
            if (!parse_dotted_key(&kp, kend, parsed, sizeof(parsed)) || kp != kend) {
                fprintf(stderr, "mangosnow: %s:%d: invalid table name '%s'\n",
                        path, line_no, name);
                valid = false;
                continue;
            }
            snprintf(table, sizeof(table), "%s", parsed);
            continue;
        }

        const char *p = text;
        char key[96];
        if (!parse_dotted_key(&p, end, key, sizeof(key)) || p >= end || *p != '=') {
            fprintf(stderr, "mangosnow: %s:%d: expected 'key = value'\n", path, line_no);
            valid = false;
            continue;
        }
        p++;
        char value[384];
        if (!parse_toml_value(&p, end, value, sizeof(value))) {
            fprintf(stderr, "mangosnow: %s:%d: invalid TOML value\n", path, line_no);
            valid = false;
            continue;
        }
        if (!trailing_ok(p, end)) {
            fprintf(stderr, "mangosnow: %s:%d: unexpected text after value\n", path, line_no);
            valid = false;
            continue;
        }

        char full[160];
        if (table[0])
            snprintf(full, sizeof(full), "%s.%s", table, key);
        else
            snprintf(full, sizeof(full), "%s", key);
        snprintf(where, sizeof(where), "%s:%d", path, line_no);
        if (!config_option_set(cfg, full, value, where))
            valid = false;
    }
    if (ferror(file))
        valid = false;
    free(line);
    return !strict || valid;
}
