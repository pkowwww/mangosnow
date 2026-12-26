#include "config_internal.h"
#include "mangosnow.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static bool parse_bool(const char *value, bool *out)
{
    if (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
        strcmp(value, "yes") == 0 || strcmp(value, "on") == 0) {
        *out = true;
        return true;
    }
    if (strcmp(value, "0") == 0 || strcmp(value, "false") == 0 ||
        strcmp(value, "no") == 0 || strcmp(value, "off") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static bool parse_color(const char *value, SnowColor *out)
{
    if (*value != '#')
        return false;
    const char *s = value + 1;
    size_t len = strlen(s);
    if (len == 3) {
        int r = hex_digit(s[0]);
        int g = hex_digit(s[1]);
        int b = hex_digit(s[2]);
        if (r < 0 || g < 0 || b < 0)
            return false;
        out->r = (uint8_t)(r * 17);
        out->g = (uint8_t)(g * 17);
        out->b = (uint8_t)(b * 17);
        return true;
    }
    if (len != 6)
        return false;
    int r0 = hex_digit(s[0]);
    int r1 = hex_digit(s[1]);
    int g0 = hex_digit(s[2]);
    int g1 = hex_digit(s[3]);
    int b0 = hex_digit(s[4]);
    int b1 = hex_digit(s[5]);
    if (r0 < 0 || r1 < 0 || g0 < 0 || g1 < 0 || b0 < 0 || b1 < 0)
        return false;
    out->r = (uint8_t)(r0 * 16 + r1);
    out->g = (uint8_t)(g0 * 16 + g1);
    out->b = (uint8_t)(b0 * 16 + b1);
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

/* A preset fills in the atmospheric parameters. Options that follow it (or
 * CLI overrides, which are applied after the file) can change any of them. */
static bool apply_preset(Config *cfg, const char *value)
{
    char name[16];
    size_t len = strlen(value);
    if (len >= 2 && ((value[0] == '"' && value[len - 1] == '"') ||
                     (value[0] == '\'' && value[len - 1] == '\''))) {
        value++;
        len -= 2;
    }
    if (len == 0 || len >= sizeof(name))
        return false;
    memcpy(name, value, len);
    name[len] = '\0';

    if (strcmp(name, "calm") == 0) {
        cfg->count = 120;
        cfg->wind = 6.0f;
        cfg->wind_gust = 3.0f;
        cfg->melt = 600.0f;
    } else if (strcmp(name, "normal") == 0) {
        cfg->count = 300;
        cfg->wind = 12.0f;
        cfg->wind_gust = 8.0f;
        cfg->melt = 300.0f;
    } else if (strcmp(name, "blizzard") == 0) {
        cfg->count = 800;
        cfg->wind = 34.0f;
        cfg->wind_gust = 22.0f;
        cfg->melt = 150.0f;
    } else {
        return false;
    }
    return true;
}

static bool parse_bool_opt(const char *value, const char *name, bool *out, const char *where)
{
    if (!parse_bool(value, out)) {
        fprintf(stderr, "mangosnow: %s: invalid %s '%s' (expected true or false)\n",
                where, name, value);
        return false;
    }
    return true;
}

static bool parse_float_opt(float *out, const char *value, const char *name, float lo,
                            float hi, bool strict_positive, const char *where)
{
    float fv;
    if (!parse_float(value, &fv) || (strict_positive && fv <= 0.0f) || fv < lo) {
        fprintf(stderr, "mangosnow: %s: invalid %s '%s'\n", where, name, value);
        return false;
    }
    if (fv > hi)
        fv = hi;
    *out = fv;
    return true;
}

static bool parse_color_opt(Config *cfg, const char *key, const char *value, const char *where)
{
    SnowColor *target = NULL;
    if (strcmp(key, "flake") == 0)
        target = &cfg->colors.flake;
    else if (strcmp(key, "flake_accent") == 0)
        target = &cfg->colors.flake_accent;
    else if (strcmp(key, "pile_light") == 0)
        target = &cfg->colors.pile_light;
    else if (strcmp(key, "pile_shadow") == 0)
        target = &cfg->colors.pile_shadow;
    else if (strcmp(key, "highlight") == 0)
        target = &cfg->colors.highlight;
    else if (strcmp(key, "stream") == 0)
        target = &cfg->colors.stream;
    if (!target)
        return false;
    SnowColor c;
    if (!parse_color(value, &c)) {
        fprintf(stderr, "mangosnow: %s: invalid color '%s' for '%s' (expected #rrggbb)\n",
                where, value, key);
        return false;
    }
    *target = c;
    cfg->colors.user_colors = true;
    return true;
}

/* Applies one fully decoded option path such as "count" or
 * "sparkles.enabled". 'where' is used as the location prefix in error
 * messages (e.g. "path/config.toml:12" or "--set"). Returns true when the
 * value was applied. */
bool config_option_set(Config *cfg, const char *path, const char *value, const char *where)
{
    long iv;
    float fv;

    if (strncmp(path, "colors.", 7) == 0) {
        const char *key = path + 7;
        if (strcmp(key, "palette") == 0) {
            SnowPalette palette;
            if (!config_parse_palette(value, &palette)) {
                fprintf(stderr,
                        "mangosnow: %s: invalid palette '%s' (expected classic, warm, cold, night or custom)\n",
                        where, value);
                return false;
            }
            if (palette == SNOW_PALETTE_CUSTOM) {
                cfg->colors.palette = SNOW_PALETTE_CUSTOM;
            } else {
                config_set_palette(cfg, palette);
            }
            cfg->colors.user_colors = true;
            return true;
        }
        if (parse_color_opt(cfg, key, value, where))
            return true;
        if (strcmp(key, "flake") == 0 || strcmp(key, "flake_accent") == 0 ||
            strcmp(key, "pile_light") == 0 || strcmp(key, "pile_shadow") == 0 ||
            strcmp(key, "highlight") == 0 || strcmp(key, "stream") == 0)
            return false;
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strncmp(path, "sparkles.", 9) == 0) {
        const char *key = path + 9;
        if (strcmp(key, "enabled") == 0)
            return parse_bool_opt(value, "sparkles.enabled", &cfg->sparkles.enabled, where);
        if (strcmp(key, "density") == 0) {
            if (!parse_float(value, &fv) || fv < 0.0f) {
                fprintf(stderr, "mangosnow: %s: invalid sparkles.density '%s'\n", where, value);
                return false;
            }
            cfg->sparkles.density = fminf(4.0f, fv);
            return true;
        }
        if (strcmp(key, "intensity") == 0)
            return parse_float_opt(&cfg->sparkles.intensity, value, "sparkles.intensity",
                                   0.0f, 2.5f, false, where);
        if (strcmp(key, "speed") == 0)
            return parse_float_opt(&cfg->sparkles.speed, value, "sparkles.speed",
                                   0.1f, 5.0f, false, where);
        if (strcmp(key, "size") == 0)
            return parse_float_opt(&cfg->sparkles.size, value, "sparkles.size",
                                   0.4f, 4.0f, false, where);
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strncmp(path, "life.", 5) == 0) {
        const char *key = path + 5;
        if (strcmp(key, "enabled") == 0)
            return parse_bool_opt(value, "life.enabled", &cfg->life.enabled, where);
        if (strcmp(key, "wobble") == 0)
            return parse_bool_opt(value, "life.wobble", &cfg->life.wobble, where);
        if (strcmp(key, "wobble_intensity") == 0)
            return parse_float_opt(&cfg->life.wobble_intensity, value, "life.wobble_intensity",
                                   0.0f, 3.0f, false, where);
        if (strcmp(key, "puffs") == 0)
            return parse_bool_opt(value, "life.puffs", &cfg->life.puffs, where);
        if (strcmp(key, "puff_intensity") == 0)
            return parse_float_opt(&cfg->life.puff_intensity, value, "life.puff_intensity",
                                   0.0f, 3.0f, false, where);
        if (strcmp(key, "cursor_trail") == 0)
            return parse_bool_opt(value, "life.cursor_trail", &cfg->life.cursor_trail, where);
        if (strcmp(key, "trail_intensity") == 0)
            return parse_float_opt(&cfg->life.trail_intensity, value, "life.trail_intensity",
                                   0.0f, 3.0f, false, where);
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strncmp(path, "pile_edges.", 11) == 0) {
        const char *key = path + 11;
        if (strcmp(key, "enabled") == 0)
            return parse_bool_opt(value, "pile_edges.enabled", &cfg->pile_edges.enabled, where);
        if (strcmp(key, "irregularity") == 0)
            return parse_float_opt(&cfg->pile_edges.irregularity, value,
                                   "pile_edges.irregularity", 0.0f, 1.5f, false, where);
        if (strcmp(key, "overhang") == 0)
            return parse_float_opt(&cfg->pile_edges.overhang, value, "pile_edges.overhang",
                                   0.0f, 2.0f, false, where);
        if (strcmp(key, "crest") == 0)
            return parse_float_opt(&cfg->pile_edges.crest, value, "pile_edges.crest",
                                   0.0f, 1.5f, false, where);
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strncmp(path, "drifts.", 7) == 0) {
        const char *key = path + 7;
        if (strcmp(key, "enabled") == 0)
            return parse_bool_opt(value, "drifts.enabled", &cfg->drifts.enabled, where);
        if (strcmp(key, "intensity") == 0)
            return parse_float_opt(&cfg->drifts.intensity, value, "drifts.intensity",
                                   0.0f, 4.0f, false, where);
        if (strcmp(key, "speed") == 0)
            return parse_float_opt(&cfg->drifts.speed, value, "drifts.speed",
                                   0.1f, 5.0f, false, where);
        if (strcmp(key, "wind_threshold") == 0)
            return parse_float_opt(&cfg->drifts.wind_threshold, value, "drifts.wind_threshold",
                                   0.0f, 500.0f, false, where);
        if (strcmp(key, "height") == 0)
            return parse_float_opt(&cfg->drifts.height, value, "drifts.height",
                                   0.25f, 4.0f, false, where);
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strncmp(path, "season.", 7) == 0) {
        const char *key = path + 7;
        if (strcmp(key, "fall") == 0)
            return parse_float_opt(&cfg->season_tune.fall, value, "season.fall",
                                   0.1f, 3.0f, false, where);
        if (strcmp(key, "sway") == 0)
            return parse_float_opt(&cfg->season_tune.sway, value, "season.sway",
                                   0.1f, 3.0f, false, where);
        if (strcmp(key, "spin") == 0)
            return parse_float_opt(&cfg->season_tune.spin, value, "season.spin",
                                   0.1f, 3.0f, false, where);
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strcmp(path, "preset") == 0) {
        if (!apply_preset(cfg, value)) {
            fprintf(stderr, "mangosnow: %s: invalid preset '%s' (expected calm, normal or blizzard)\n",
                    where, value);
            return false;
        }
    } else if (strcmp(path, "count") == 0 || strcmp(path, "snowflakes") == 0 ||
               strcmp(path, "amount") == 0) {
        if (!parse_long(value, &iv) || iv < 0) {
            fprintf(stderr, "mangosnow: %s: invalid count '%s'\n", where, value);
            return false;
        }
        cfg->count = iv > MAX_FLAKES ? MAX_FLAKES : (int)iv;
    } else if (strcmp(path, "wind") == 0) {
        if (!parse_float(value, &fv)) {
            fprintf(stderr, "mangosnow: %s: invalid wind '%s'\n", where, value);
            return false;
        }
        cfg->wind = fmaxf(-500.0f, fminf(500.0f, fv));
    } else if (strcmp(path, "wind_gust") == 0 || strcmp(path, "gust") == 0) {
        if (!parse_float(value, &fv) || fv < 0.0f) {
            fprintf(stderr, "mangosnow: %s: invalid wind_gust '%s'\n", where, value);
            return false;
        }
        cfg->wind_gust = fminf(500.0f, fv);
    } else if (strcmp(path, "depth_layers") == 0) {
        if (!parse_long(value, &iv) || iv < 1) {
            fprintf(stderr, "mangosnow: %s: invalid depth_layers '%s' (expected 1..3)\n",
                    where, value);
            return false;
        }
        cfg->depth_layers = iv > 3 ? 3 : (int)iv;
    } else if (strcmp(path, "fps") == 0) {
        if (!parse_long(value, &iv) || iv < 1) {
            fprintf(stderr, "mangosnow: %s: invalid fps '%s'\n", where, value);
            return false;
        }
        cfg->fps = iv > 240 ? 240 : (int)iv;
    } else if (strcmp(path, "melt") == 0 || strcmp(path, "melt_time") == 0 ||
               strcmp(path, "melt_seconds") == 0) {
        if (!parse_float(value, &fv) || fv <= 0.0f) {
            fprintf(stderr, "mangosnow: %s: invalid melt time '%s'\n", where, value);
            return false;
        }
        cfg->melt = fmaxf(1.0f, fminf(86400.0f, fv));
    } else if (strcmp(path, "layer") == 0) {
        SnowLayer layer;
        if (!parse_layer(value, &layer)) {
            fprintf(stderr, "mangosnow: %s: invalid layer '%s' (expected background, bottom, top or overlay)\n",
                    where, value);
            return false;
        }
        cfg->layer = layer;
    } else if (strcmp(path, "rounding") == 0 || strcmp(path, "corner_radius") == 0 ||
               strcmp(path, "radius") == 0) {
        if (!parse_float(value, &fv) || fv < 0.0f) {
            fprintf(stderr, "mangosnow: %s: invalid rounding '%s'\n", where, value);
            return false;
        }
        cfg->rounding = fminf(64.0f, fv);
    } else if (strcmp(path, "snowmen") == 0 || strcmp(path, "snowballs") == 0) {
        if (!parse_bool_opt(value, "snowmen", &cfg->snowmen, where))
            return false;
    } else if (strcmp(path, "season") == 0) {
        char name[16];
        size_t len = strlen(value);
        if (len >= 2 && ((value[0] == '"' && value[len - 1] == '"') ||
                         (value[0] == '\'' && value[len - 1] == '\''))) {
            value++;
            len -= 2;
        }
        if (len == 0 || len >= sizeof(name)) {
            fprintf(stderr, "mangosnow: %s: invalid season '%s' (expected snow, leaves or petals)\n",
                    where, value);
            return false;
        }
        memcpy(name, value, len);
        name[len] = '\0';
        SnowSeason season;
        if (!config_parse_season(name, &season)) {
            fprintf(stderr, "mangosnow: %s: invalid season '%s' (expected snow, leaves or petals)\n",
                    where, name);
            return false;
        }
        cfg->season = season;
    } else {
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }
    return true;
}

/* Applies one 'KEY = VALUE' pair as an override. 'where' names the source in
 * error messages, e.g. "--set" or the CLI flag it came from ("--count"). */
bool config_apply_override_where(Config *cfg, const char *pair, const char *where)
{
    char buf[256];

    if (strlen(pair) >= sizeof(buf)) {
        fprintf(stderr, "mangosnow: %s: value too long\n", where);
        return false;
    }
    strcpy(buf, pair);

    char *text = trim(buf);
    char *eq = strchr(text, '=');
    if (!eq) {
        fprintf(stderr, "mangosnow: %s '%s': expected 'key = value'\n", where, pair);
        return false;
    }
    *eq = '\0';
    char *key = trim(text);
    char *value = trim(eq + 1);
    size_t vlen = strlen(value);
    if (vlen >= 2 && ((value[0] == '"' && value[vlen - 1] == '"') ||
                      (value[0] == '\'' && value[vlen - 1] == '\''))) {
        value[vlen - 1] = '\0';
        value++;
    }
    if (*key == '\0' || *value == '\0') {
        fprintf(stderr, "mangosnow: %s '%s': empty key or value\n", where, pair);
        return false;
    }
    return config_option_set(cfg, key, value, where);
}

bool config_apply_override(Config *cfg, const char *pair)
{
    return config_apply_override_where(cfg, pair, "--set");
}
