#include "mangosnow.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- waybar config auto-detection --------------------------------- */

static bool parse_long(const char *value, long *out)
{
    char *end = NULL;
    errno = 0;
    long v = strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0')
        return false;
    *out = v;
    return true;
}

static char *read_file_text(const char *path, size_t *len_out)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;
    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf) {
        fclose(file);
        return NULL;
    }
    for (;;) {
        if (len == cap) {
            cap *= 2;
            char *next = realloc(buf, cap);
            if (!next) {
                free(buf);
                fclose(file);
                return NULL;
            }
            buf = next;
        }
        size_t n = fread(buf + len, 1, cap - len, file);
        len += n;
        if (n == 0) {
            if (ferror(file)) {
                free(buf);
                fclose(file);
                return NULL;
            }
            break;
        }
    }
    fclose(file);
    *len_out = len;
    return buf;
}

static void skip_json_space(const char **pos, const char *end)
{
    const char *p = *pos;
    for (;;) {
        while (p < end && isspace((unsigned char)*p))
            p++;
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            p += 2;
            while (p < end && *p != '\n')
                p++;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/'))
                p++;
            p = p + 1 < end ? p + 2 : end;
            continue;
        }
        break;
    }
    *pos = p;
}

static bool parse_json_string(const char **pos, const char *end, char *out, size_t cap)
{
    const char *p = *pos;
    if (p >= end || *p != '"')
        return false;
    p++;
    size_t n = 0;
    while (p < end && *p != '"') {
        char c = *p++;
        if (c == '\\' && p < end) {
            char esc = *p++;
            if (esc == 'n')
                c = '\n';
            else if (esc == 't')
                c = '\t';
            else
                c = esc;
        }
        if (out && n + 1 < cap)
            out[n++] = c;
    }
    if (p >= end)
        return false;
    p++;
    if (out && cap > 0)
        out[n] = '\0';
    *pos = p;
    return true;
}

static void skip_json_value(const char **pos, const char *end)
{
    const char *p = *pos;
    if (p >= end)
        return;
    if (*p == '"') {
        (void)parse_json_string(&p, end, NULL, 0);
        *pos = p;
        return;
    }
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (p < end) {
            skip_json_space(&p, end);
            if (p >= end)
                break;
            if (*p == '"') {
                if (!parse_json_string(&p, end, NULL, 0))
                    break;
                continue;
            }
            if (*p == '{' || *p == '[') {
                depth++;
                p++;
            } else if (*p == '}' || *p == ']') {
                depth--;
                p++;
                if (depth <= 0)
                    break;
            } else {
                p++;
            }
        }
        *pos = p;
        return;
    }
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           !isspace((unsigned char)*p))
        p++;
    *pos = p;
}

static void parse_waybar_config_text(const char *text, size_t len, BarConfig *bar)
{
    const char *p = text;
    const char *end = text + len;
    skip_json_space(&p, end);
    if (p >= end || *p != '{')
        return;
    p++;
    bar->valid = true;

    while (p < end) {
        skip_json_space(&p, end);
        if (p >= end)
            break;
        if (*p == '}') {
            p++;
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '"')
            break;
        char key[64];
        if (!parse_json_string(&p, end, key, sizeof(key)))
            break;
        skip_json_space(&p, end);
        if (p >= end || *p != ':')
            break;
        p++;
        skip_json_space(&p, end);
        if (p >= end)
            break;

        if (*p == '"') {
            char val[64];
            if (!parse_json_string(&p, end, val, sizeof(val)))
                break;
            if (strcmp(key, "position") == 0) {
                if (strcmp(val, "bottom") == 0)
                    bar->bottom = true;
                else if (strcmp(val, "top") == 0)
                    bar->bottom = false;
            }
        } else if (*p == '{' || *p == '[') {
            skip_json_value(&p, end);
        } else {
            const char *start = p;
            while (p < end && *p != ',' && *p != '}' &&
                   !isspace((unsigned char)*p))
                p++;
            char val[64];
            size_t vlen = (size_t)(p - start);
            if (vlen >= sizeof(val))
                vlen = sizeof(val) - 1;
            memcpy(val, start, vlen);
            val[vlen] = '\0';
            long num;
            if (strcmp(key, "height") == 0 && parse_long(val, &num) &&
                num > 0 && num <= 1000) {
                bar->height = (int)num;
            } else if (strcmp(key, "width") == 0 && parse_long(val, &num) &&
                       num >= 0 && num <= 10000) {
                bar->width = (int)num;
            } else if (strcmp(key, "margin-top") == 0 && parse_long(val, &num) &&
                       num >= 0 && num <= 4000) {
                bar->margin_top = (int)num;
            } else if (strcmp(key, "margin-bottom") == 0 && parse_long(val, &num) &&
                       num >= 0 && num <= 4000) {
                bar->margin_bottom = (int)num;
            } else if (strcmp(key, "margin-left") == 0 && parse_long(val, &num) &&
                       num >= 0 && num <= 4000) {
                bar->margin_left = (int)num;
            } else if (strcmp(key, "margin-right") == 0 && parse_long(val, &num) &&
                       num >= 0 && num <= 4000) {
                bar->margin_right = (int)num;
            }
        }
    }
}

bool bar_config_load(BarConfig *bar)
{
    memset(bar, 0, sizeof(*bar));
    bar->height = 30;

    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char base[1024];
    if (xdg && *xdg)
        snprintf(base, sizeof(base), "%s/waybar", xdg);
    else if (home && *home)
        snprintf(base, sizeof(base), "%s/.config/waybar", home);
    else
        snprintf(base, sizeof(base), ".config/waybar");

    static const char *const names[] = { "config.jsonc", "config.json", "config" };
    char path[1200];
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", base, names[i]);
        size_t len = 0;
        char *text = read_file_text(path, &len);
        if (!text)
            continue;
        bar->height = 30;
        bar->width = 0;
        bar->bottom = false;
        bar->margin_top = 0;
        bar->margin_bottom = 0;
        bar->margin_left = 0;
        bar->margin_right = 0;
        bar->valid = false;
        parse_waybar_config_text(text, len, bar);
        free(text);
        if (bar->valid)
            return true;
    }
    memset(bar, 0, sizeof(*bar));
    return false;
}
