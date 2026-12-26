#include "config_internal.h"
#include "mangosnow.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

static char default_path[1024];

static const SnowColor palette_classic[6] = {
    { 250, 247, 242 }, /* flake */
    { 250, 247, 242 }, /* flake_accent */
    { 250, 247, 242 }, /* pile_light */
    { 198, 191, 182 }, /* pile_shadow */
    { 255, 253, 245 }, /* highlight */
    { 245, 243, 238 }, /* stream */
};

static const SnowColor palette_warm[6] = {
    { 255, 244, 224 },
    { 255, 214, 166 },
    { 255, 246, 228 },
    { 210, 176, 144 },
    { 255, 224, 166 },
    { 255, 238, 212 },
};

static const SnowColor palette_cold[6] = {
    { 235, 247, 255 },
    { 185, 224, 255 },
    { 238, 248, 255 },
    { 162, 192, 220 },
    { 214, 240, 255 },
    { 220, 242, 255 },
};

static const SnowColor palette_night[6] = {
    { 214, 228, 255 },
    { 160, 190, 255 },
    { 222, 232, 248 },
    { 105, 127, 168 },
    { 238, 244, 255 },
    { 186, 208, 255 },
};

static const char *const palette_names[] = {
    [SNOW_PALETTE_CLASSIC] = "classic",
    [SNOW_PALETTE_WARM] = "warm",
    [SNOW_PALETTE_COLD] = "cold",
    [SNOW_PALETTE_NIGHT] = "night",
    [SNOW_PALETTE_CUSTOM] = "custom",
};

static void apply_palette_colors(Config *cfg, SnowPalette palette)
{
    const SnowColor *src = palette_classic;
    if (palette == SNOW_PALETTE_WARM)
        src = palette_warm;
    else if (palette == SNOW_PALETTE_COLD)
        src = palette_cold;
    else if (palette == SNOW_PALETTE_NIGHT)
        src = palette_night;
    cfg->colors.palette = palette;
    cfg->colors.flake = src[0];
    cfg->colors.flake_accent = src[1];
    cfg->colors.pile_light = src[2];
    cfg->colors.pile_shadow = src[3];
    cfg->colors.highlight = src[4];
    cfg->colors.stream = src[5];
}

static bool parse_palette(const char *value, SnowPalette *out)
{
    if (strcmp(value, "classic") == 0 || strcmp(value, "default") == 0)
        *out = SNOW_PALETTE_CLASSIC;
    else if (strcmp(value, "warm") == 0)
        *out = SNOW_PALETTE_WARM;
    else if (strcmp(value, "cold") == 0 || strcmp(value, "cool") == 0)
        *out = SNOW_PALETTE_COLD;
    else if (strcmp(value, "night") == 0 || strcmp(value, "dark") == 0)
        *out = SNOW_PALETTE_NIGHT;
    else if (strcmp(value, "custom") == 0)
        *out = SNOW_PALETTE_CUSTOM;
    else
        return false;
    return true;
}

void config_defaults(Config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->count = 300;
    cfg->wind = 12.0f;
    cfg->wind_gust = 8.0f;
    cfg->fps = 60;
    cfg->melt = 300.0f;
    cfg->layer = SNOW_LAYER_OVERLAY;
    cfg->rounding = 0.0f;
    cfg->depth_layers = 3;
    cfg->snowmen = false;

    apply_palette_colors(cfg, SNOW_PALETTE_CLASSIC);

    cfg->sparkles.enabled = true;
    cfg->sparkles.density = 1.0f;
    cfg->sparkles.intensity = 1.0f;
    cfg->sparkles.speed = 1.0f;
    cfg->sparkles.size = 1.0f;

    cfg->life.enabled = true;
    cfg->life.wobble = true;
    cfg->life.wobble_intensity = 1.0f;
    cfg->life.puffs = true;
    cfg->life.puff_intensity = 1.0f;
    cfg->life.cursor_trail = true;
    cfg->life.trail_intensity = 1.0f;

    cfg->pile_edges.enabled = true;
    cfg->pile_edges.irregularity = 0.35f;
    cfg->pile_edges.overhang = 0.65f;
    cfg->pile_edges.crest = 0.35f;

    cfg->drifts.enabled = true;
    cfg->drifts.intensity = 1.0f;
    cfg->drifts.speed = 1.0f;
    cfg->drifts.wind_threshold = 14.0f;
    cfg->drifts.height = 1.0f;
}

const char *config_default_path(void)
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");

    if (xdg && *xdg) {
        snprintf(default_path, sizeof(default_path), "%s/mangosnow/config.toml", xdg);
    } else if (home && *home) {
        snprintf(default_path, sizeof(default_path), "%s/.config/mangosnow/config.toml", home);
    } else {
        snprintf(default_path, sizeof(default_path), ".config/mangosnow/config.toml");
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

static void format_color(const SnowColor *c, char out[8])
{
    snprintf(out, 8, "#%02x%02x%02x", (unsigned)c->r, (unsigned)c->g, (unsigned)c->b);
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

static bool parse_bool_opt(Config *cfg, const char *value, const char *name,
                           bool *out, const char *where)
{
    if (!parse_bool(value, out)) {
        fprintf(stderr, "mangosnow: %s: invalid %s '%s' (expected true or false)\n",
                where, name, value);
        return false;
    }
    (void)cfg;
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
            if (!parse_palette(value, &palette)) {
                fprintf(stderr,
                        "mangosnow: %s: invalid palette '%s' (expected classic, warm, cold, night or custom)\n",
                        where, value);
                return false;
            }
            if (palette == SNOW_PALETTE_CUSTOM) {
                cfg->colors.palette = SNOW_PALETTE_CUSTOM;
            } else {
                apply_palette_colors(cfg, palette);
            }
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
            return parse_bool_opt(cfg, value, "sparkles.enabled", &cfg->sparkles.enabled, where);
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
            return parse_bool_opt(cfg, value, "life.enabled", &cfg->life.enabled, where);
        if (strcmp(key, "wobble") == 0)
            return parse_bool_opt(cfg, value, "life.wobble", &cfg->life.wobble, where);
        if (strcmp(key, "wobble_intensity") == 0)
            return parse_float_opt(&cfg->life.wobble_intensity, value, "life.wobble_intensity",
                                   0.0f, 3.0f, false, where);
        if (strcmp(key, "puffs") == 0)
            return parse_bool_opt(cfg, value, "life.puffs", &cfg->life.puffs, where);
        if (strcmp(key, "puff_intensity") == 0)
            return parse_float_opt(&cfg->life.puff_intensity, value, "life.puff_intensity",
                                   0.0f, 3.0f, false, where);
        if (strcmp(key, "cursor_trail") == 0)
            return parse_bool_opt(cfg, value, "life.cursor_trail", &cfg->life.cursor_trail, where);
        if (strcmp(key, "trail_intensity") == 0)
            return parse_float_opt(&cfg->life.trail_intensity, value, "life.trail_intensity",
                                   0.0f, 3.0f, false, where);
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, path);
        return false;
    }

    if (strncmp(path, "pile_edges.", 11) == 0) {
        const char *key = path + 11;
        if (strcmp(key, "enabled") == 0)
            return parse_bool_opt(cfg, value, "pile_edges.enabled", &cfg->pile_edges.enabled, where);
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
            return parse_bool_opt(cfg, value, "drifts.enabled", &cfg->drifts.enabled, where);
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
        if (!parse_bool_opt(cfg, value, "snowmen", &cfg->snowmen, where))
            return false;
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

void config_print(const Config *cfg)
{
    static const char *layer_names[] = {
        [SNOW_LAYER_BACKGROUND] = "background",
        [SNOW_LAYER_BOTTOM] = "bottom",
        [SNOW_LAYER_TOP] = "top",
        [SNOW_LAYER_OVERLAY] = "overlay",
    };
    int layer = (int)cfg->layer;
    int palette = (int)cfg->colors.palette;
    const char *layer_name =
        layer >= 0 && layer < (int)(sizeof(layer_names) / sizeof(layer_names[0]))
            ? layer_names[layer] : "overlay";
    const char *palette_name =
        palette >= 0 && palette < (int)(sizeof(palette_names) / sizeof(palette_names[0]))
            ? palette_names[palette] : "classic";
    char flake[8], accent[8], light[8], shadow[8], highlight[8], stream[8];
    format_color(&cfg->colors.flake, flake);
    format_color(&cfg->colors.flake_accent, accent);
    format_color(&cfg->colors.pile_light, light);
    format_color(&cfg->colors.pile_shadow, shadow);
    format_color(&cfg->colors.highlight, highlight);
    format_color(&cfg->colors.stream, stream);

    printf("count = %d\n", cfg->count);
    printf("wind = %g\n", (double)cfg->wind);
    printf("wind_gust = %g\n", (double)cfg->wind_gust);
    printf("fps = %d\n", cfg->fps);
    printf("melt = %g\n", (double)cfg->melt);
    printf("layer = \"%s\"\n", layer_name);
    printf("rounding = %g\n", (double)cfg->rounding);
    printf("depth_layers = %d\n", cfg->depth_layers);
    printf("snowmen = %s\n", cfg->snowmen ? "true" : "false");

    printf("\n[colors]\n");
    printf("palette = \"%s\"\n", palette_name);
    printf("flake = \"%s\"\n", flake);
    printf("flake_accent = \"%s\"\n", accent);
    printf("pile_light = \"%s\"\n", light);
    printf("pile_shadow = \"%s\"\n", shadow);
    printf("highlight = \"%s\"\n", highlight);
    printf("stream = \"%s\"\n", stream);

    printf("\n[sparkles]\n");
    printf("enabled = %s\n", cfg->sparkles.enabled ? "true" : "false");
    printf("density = %g\n", (double)cfg->sparkles.density);
    printf("intensity = %g\n", (double)cfg->sparkles.intensity);
    printf("speed = %g\n", (double)cfg->sparkles.speed);
    printf("size = %g\n", (double)cfg->sparkles.size);

    printf("\n[life]\n");
    printf("enabled = %s\n", cfg->life.enabled ? "true" : "false");
    printf("wobble = %s\n", cfg->life.wobble ? "true" : "false");
    printf("wobble_intensity = %g\n", (double)cfg->life.wobble_intensity);
    printf("puffs = %s\n", cfg->life.puffs ? "true" : "false");
    printf("puff_intensity = %g\n", (double)cfg->life.puff_intensity);
    printf("cursor_trail = %s\n", cfg->life.cursor_trail ? "true" : "false");
    printf("trail_intensity = %g\n", (double)cfg->life.trail_intensity);

    printf("\n[pile_edges]\n");
    printf("enabled = %s\n", cfg->pile_edges.enabled ? "true" : "false");
    printf("irregularity = %g\n", (double)cfg->pile_edges.irregularity);
    printf("overhang = %g\n", (double)cfg->pile_edges.overhang);
    printf("crest = %g\n", (double)cfg->pile_edges.crest);

    printf("\n[drifts]\n");
    printf("enabled = %s\n", cfg->drifts.enabled ? "true" : "false");
    printf("intensity = %g\n", (double)cfg->drifts.intensity);
    printf("speed = %g\n", (double)cfg->drifts.speed);
    printf("wind_threshold = %g\n", (double)cfg->drifts.wind_threshold);
    printf("height = %g\n", (double)cfg->drifts.height);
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

    bool ok = config_parse_toml_stream(cfg, path, file);
    fclose(file);
    return ok;
}


/* --- config file watcher ------------------------------------------------ */

/* Watches the config file so it can be reloaded without a restart. The file
 * is watched with IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF (write-in-
 * place edits, replacement, removal) and the parent directory with
 * IN_CLOSE_WRITE | IN_MOVED_TO (editors usually save through rename(2),
 * which the file watch cannot see once the old inode is gone). When the file
 * does not exist yet, the directory watch catches its creation. Changes are
 * deduplicated by comparing mtime and size against the last applied state so
 * editor churn does not restart the physics. SIGHUP keeps forcing a reload
 * manually. */

static long long stat_snapshot(const char *path, long long *size_out)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        *size_out = -1;
        return -1;
    }
    *size_out = (long long)st.st_size;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + (long long)st.st_mtim.tv_nsec;
}

static void config_watch_rebuild(ConfigWatch *w)
{
    if (w->fd >= 0) {
        close(w->fd);
        w->fd = -1;
    }
    w->file_wd = -1;
    w->dir_wd = -1;

    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
        return;
    w->fd = fd;

    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", w->path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir)
        *slash = '\0';
    else if (slash)
        dir[1] = '\0';
    else
        snprintf(dir, sizeof(dir), ".");
    w->dir_wd = inotify_add_watch(w->fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO);
    if (w->dir_wd < 0)
        fprintf(stderr, "mangosnow: cannot watch the directory of '%s': %s\n",
                w->path, strerror(errno));

    struct stat st;
    if (stat(w->path, &st) == 0) {
        w->file_wd = inotify_add_watch(w->fd, w->path,
                                       IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF);
        if (w->file_wd < 0)
            fprintf(stderr, "mangosnow: cannot watch '%s': %s\n", w->path, strerror(errno));
    }
}

void config_watch_init(ConfigWatch *w, const char *path)
{
    memset(w, 0, sizeof(*w));
    snprintf(w->path, sizeof(w->path), "%s", path);
    const char *base = strrchr(w->path, '/');
    base = base ? base + 1 : w->path;
    size_t base_len = strlen(base);
    if (base_len >= sizeof(w->name))
        base_len = sizeof(w->name) - 1;
    memcpy(w->name, base, base_len);
    w->name[base_len] = '\0';
    w->fd = -1;
    w->file_wd = -1;
    w->dir_wd = -1;
    config_watch_mark_applied(w);
    config_watch_rebuild(w);
    if (w->fd < 0)
        fprintf(stderr, "mangosnow: inotify unavailable, config hot-reload disabled (SIGHUP still works)\n");
}

/* Drains pending inotify events. Returns true when the file content differs
 * from the last applied snapshot, so the caller can run a reload. */
bool config_watch_consume(ConfigWatch *w)
{
    if (w->fd < 0)
        return false;

    bool changed = false;
    bool structural = false;
    for (;;) {
        union {
            struct inotify_event align;
            char buf[4096];
        } u;
        ssize_t n = read(w->fd, u.buf, sizeof(u.buf));
        if (n <= 0)
            break;
        size_t used = (size_t)n;
        size_t off = 0;
        while (off + sizeof(struct inotify_event) <= used) {
            const struct inotify_event *ev = (const struct inotify_event *)(u.buf + off);
            size_t next = off + sizeof(*ev) + ev->len;
            if (next > used)
                break;
            off = next;
            if (ev->mask & IN_Q_OVERFLOW) {
                changed = true;
                continue;
            }
            if (ev->wd == w->file_wd) {
                if (ev->mask & (IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF))
                    changed = true;
                if (ev->mask & (IN_MOVE_SELF | IN_DELETE_SELF | IN_IGNORED)) {
                    w->file_wd = -1;
                    structural = true;
                }
            } else if (ev->wd == w->dir_wd) {
                if ((ev->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) && ev->len > 0 &&
                    strcmp(ev->name, w->name) == 0) {
                    changed = true;
                    structural = true;
                }
            }
        }
        if (n < (ssize_t)sizeof(u.buf))
            break;
    }

    if (structural)
        config_watch_rebuild(w);
    if (!changed)
        return false;
    long long size = 0;
    long long mtime = stat_snapshot(w->path, &size);
    return mtime != w->mtime_ns || size != w->size;
}

void config_watch_mark_applied(ConfigWatch *w)
{
    long long size = 0;
    w->mtime_ns = stat_snapshot(w->path, &size);
    w->size = size;
}

void config_watch_stop(ConfigWatch *w)
{
    if (w->fd >= 0)
        close(w->fd);
    w->fd = -1;
    w->file_wd = -1;
    w->dir_wd = -1;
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

    static const char *names[] = { "config.jsonc", "config.json", "config" };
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
