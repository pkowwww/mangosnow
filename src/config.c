#include "mangosnow.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char default_path[1024];

void config_defaults(Config *cfg)
{
    cfg->count = 300;
    cfg->wind = 12.0f;
    cfg->fps = 60;
    cfg->melt = 300.0f;
    cfg->layer = SNOW_LAYER_OVERLAY;
    cfg->rounding = 0.0f;
}

const char *config_default_path(void)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");

    if (xdg && *xdg) {
        snprintf(default_path, sizeof(default_path), "%s/mangosnow/config", xdg);
    } else if (home && *home) {
        snprintf(default_path, sizeof(default_path), "%s/.config/mangosnow/config", home);
    } else {
        snprintf(default_path, sizeof(default_path), ".config/mangosnow/config");
    }
    return default_path;
}

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s))
        s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return s;
}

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

static bool parse_float(const char *value, float *out)
{
    char *end = NULL;
    errno = 0;
    float v = strtof(value, &end);
    if (errno != 0 || end == value || *end != '\0' || !isfinite(v))
        return false;
    *out = v;
    return true;
}

static bool parse_layer(const char *value, SnowLayer *out)
{
    if (strcmp(value, "background") == 0 || strcmp(value, "bg") == 0 || strcmp(value, "0") == 0)
        *out = SNOW_LAYER_BACKGROUND;
    else if (strcmp(value, "bottom") == 0 || strcmp(value, "1") == 0)
        *out = SNOW_LAYER_BOTTOM;
    else if (strcmp(value, "top") == 0 || strcmp(value, "2") == 0)
        *out = SNOW_LAYER_TOP;
    else if (strcmp(value, "overlay") == 0 || strcmp(value, "3") == 0)
        *out = SNOW_LAYER_OVERLAY;
    else
        return false;
    return true;
}

static void apply_option(Config *cfg, const char *key, const char *value, const char *path, int line)
{
    long iv;
    float fv;

    if (strcmp(key, "count") == 0 || strcmp(key, "snowflakes") == 0 || strcmp(key, "amount") == 0) {
        if (!parse_long(value, &iv) || iv < 0) {
            fprintf(stderr, "mangosnow: %s:%d: invalid count '%s'\n", path, line, value);
            return;
        }
        cfg->count = iv > MAX_FLAKES ? MAX_FLAKES : (int)iv;
    } else if (strcmp(key, "wind") == 0) {
        if (!parse_float(value, &fv)) {
            fprintf(stderr, "mangosnow: %s:%d: invalid wind '%s'\n", path, line, value);
            return;
        }
        cfg->wind = fmaxf(-500.0f, fminf(500.0f, fv));
    } else if (strcmp(key, "fps") == 0) {
        if (!parse_long(value, &iv) || iv < 1) {
            fprintf(stderr, "mangosnow: %s:%d: invalid fps '%s'\n", path, line, value);
            return;
        }
        cfg->fps = iv > 240 ? 240 : (int)iv;
    } else if (strcmp(key, "melt") == 0 || strcmp(key, "melt_time") == 0 ||
               strcmp(key, "melt_seconds") == 0) {
        if (!parse_float(value, &fv) || fv <= 0.0f) {
            fprintf(stderr, "mangosnow: %s:%d: invalid melt time '%s'\n", path, line, value);
            return;
        }
        cfg->melt = fmaxf(1.0f, fminf(86400.0f, fv));
    } else if (strcmp(key, "layer") == 0) {
        SnowLayer layer;
        if (!parse_layer(value, &layer)) {
            fprintf(stderr, "mangosnow: %s:%d: invalid layer '%s' (expected background, bottom, top or overlay)\n",
                    path, line, value);
            return;
        }
        cfg->layer = layer;
    } else if (strcmp(key, "rounding") == 0 || strcmp(key, "corner_radius") == 0 ||
               strcmp(key, "radius") == 0) {
        if (!parse_float(value, &fv) || fv < 0.0f) {
            fprintf(stderr, "mangosnow: %s:%d: invalid rounding '%s'\n", path, line, value);
            return;
        }
        cfg->rounding = fminf(64.0f, fv);
    } else {
        fprintf(stderr, "mangosnow: %s:%d: unknown option '%s'\n", path, line, key);
    }
}

bool config_load(Config *cfg, const char *path, bool explicit_path)
{
    FILE *file = fopen(path, "r");
    if (!file) {
        if (explicit_path) {
            fprintf(stderr, "mangosnow: cannot open config '%s': %s\n", path, strerror(errno));
            return false;
        }
        return true;
    }

    char line_buf[512];
    int line = 0;
    while (fgets(line_buf, sizeof(line_buf), file)) {
        line++;
        char *text = trim(line_buf);
        if (*text == '\0' || *text == '#' || *text == ';')
            continue;

        char *eq = strchr(text, '=');
        if (!eq) {
            fprintf(stderr, "mangosnow: %s:%d: expected 'key = value'\n", path, line);
            continue;
        }
        *eq = '\0';
        char *key = trim(text);
        char *value = eq + 1;
        char *comment = strpbrk(value, "#;");
        if (comment)
            *comment = '\0';
        value = trim(value);
        if (*key == '\0' || *value == '\0') {
            fprintf(stderr, "mangosnow: %s:%d: empty key or value\n", path, line);
            continue;
        }
        apply_option(cfg, key, value, path, line);
    }

    fclose(file);
    return true;
}
