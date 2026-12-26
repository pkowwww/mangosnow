#include "config_internal.h"
#include "mangosnow.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* Season palettes. They only kick in while the classic palette is untouched,
 * so explicit colors always win. */
static const SnowColor season_leaves[6] = {
    { 232, 142, 51 },  /* flake */
    { 197, 84, 34 },   /* flake_accent */
    { 217, 116, 44 },  /* pile_light */
    { 133, 62, 22 },   /* pile_shadow */
    { 255, 186, 104 }, /* highlight */
    { 199, 116, 46 },  /* stream */
};

static const SnowColor season_petals[6] = {
    { 250, 208, 224 },
    { 244, 166, 199 },
    { 252, 224, 236 },
    { 210, 154, 178 },
    { 255, 238, 245 },
    { 249, 214, 228 },
};

static const char *const palette_names[] = {
    [SNOW_PALETTE_CLASSIC] = "classic",
    [SNOW_PALETTE_WARM] = "warm",
    [SNOW_PALETTE_COLD] = "cold",
    [SNOW_PALETTE_NIGHT] = "night",
    [SNOW_PALETTE_CUSTOM] = "custom",
};

bool config_parse_palette(const char *value, SnowPalette *out)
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

void config_set_palette(Config *cfg, SnowPalette palette)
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

const char *config_palette_name(SnowPalette palette)
{
    int index = (int)palette;
    if (index < 0 || index >= (int)(sizeof(palette_names) / sizeof(palette_names[0])))
        return "classic";
    return palette_names[index] ? palette_names[index] : "classic";
}

static const char *const season_names[] = {
    [SEASON_SNOW] = "snow",
    [SEASON_LEAVES] = "leaves",
    [SEASON_PETALS] = "petals",
};

bool config_parse_season(const char *value, SnowSeason *out)
{
    if (strcmp(value, "snow") == 0 || strcmp(value, "winter") == 0)
        *out = SEASON_SNOW;
    else if (strcmp(value, "leaves") == 0 || strcmp(value, "autumn") == 0 ||
             strcmp(value, "fall") == 0)
        *out = SEASON_LEAVES;
    else if (strcmp(value, "petals") == 0 || strcmp(value, "spring") == 0)
        *out = SEASON_PETALS;
    else
        return false;
    return true;
}

const char *config_season_name(SnowSeason season)
{
    int index = (int)season;
    if (index < 0 || index >= (int)(sizeof(season_names) / sizeof(season_names[0])))
        return "snow";
    return season_names[index] ? season_names[index] : "snow";
}

/* Fills cfg->colors with the season's default colors while a non-snow season
 * is active and the user has not picked colors of their own. Explicit
 * palettes and hex colors always win. */
void config_resolve_colors(Config *cfg)
{
    if (cfg->season == SEASON_SNOW || cfg->colors.user_colors)
        return;
    const SnowColor *src =
        cfg->season == SEASON_LEAVES ? season_leaves : season_petals;
    cfg->colors.flake = src[0];
    cfg->colors.flake_accent = src[1];
    cfg->colors.pile_light = src[2];
    cfg->colors.pile_shadow = src[3];
    cfg->colors.highlight = src[4];
    cfg->colors.stream = src[5];
}

void config_format_color(const SnowColor *c, char out[8])
{
    snprintf(out, 8, "#%02x%02x%02x", (unsigned)c->r, (unsigned)c->g, (unsigned)c->b);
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
    cfg->season = SEASON_SNOW;
    cfg->season_tune.fall = 1.0f;
    cfg->season_tune.sway = 1.0f;
    cfg->season_tune.spin = 1.0f;

    config_set_palette(cfg, SNOW_PALETTE_CLASSIC);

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

void config_print(const Config *cfg)
{
    static const char *const layer_names[] = {
        [SNOW_LAYER_BACKGROUND] = "background",
        [SNOW_LAYER_BOTTOM] = "bottom",
        [SNOW_LAYER_TOP] = "top",
        [SNOW_LAYER_OVERLAY] = "overlay",
    };
    int layer_index = (int)cfg->layer;
    const char *layer_name =
        layer_index >= 0 && layer_index < (int)(sizeof(layer_names) / sizeof(layer_names[0]))
            ? layer_names[layer_index] : "overlay";
    char flake[8], accent[8], light[8], shadow[8], highlight[8], stream[8];
    config_format_color(&cfg->colors.flake, flake);
    config_format_color(&cfg->colors.flake_accent, accent);
    config_format_color(&cfg->colors.pile_light, light);
    config_format_color(&cfg->colors.pile_shadow, shadow);
    config_format_color(&cfg->colors.highlight, highlight);
    config_format_color(&cfg->colors.stream, stream);

    printf("count = %d\n", cfg->count);
    printf("wind = %g\n", (double)cfg->wind);
    printf("wind_gust = %g\n", (double)cfg->wind_gust);
    printf("fps = %d\n", cfg->fps);
    printf("melt = %g\n", (double)cfg->melt);
    printf("layer = \"%s\"\n", layer_name);
    printf("rounding = %g\n", (double)cfg->rounding);
    printf("depth_layers = %d\n", cfg->depth_layers);
    printf("snowmen = %s\n", cfg->snowmen ? "true" : "false");
    printf("season = \"%s\"\n", config_season_name(cfg->season));

    printf("\n[colors]\n");
    printf("palette = \"%s\"\n", config_palette_name(cfg->colors.palette));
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

    printf("\n[season]\n");
    printf("fall = %g\n", (double)cfg->season_tune.fall);
    printf("sway = %g\n", (double)cfg->season_tune.sway);
    printf("spin = %g\n", (double)cfg->season_tune.spin);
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
