#ifndef CONFIG_INTERNAL_H
#define CONFIG_INTERNAL_H

#include "mangosnow.h"

#include <stdio.h>

bool config_option_set(Config *cfg, const char *path, const char *value, const char *where);
bool config_parse_toml_stream(Config *cfg, const char *path, FILE *file);

/* Shared palette helpers used by defaults, the option parser and printing. */
bool config_parse_palette(const char *value, SnowPalette *out);
void config_set_palette(Config *cfg, SnowPalette palette);
const char *config_palette_name(SnowPalette palette);
void config_format_color(const SnowColor *c, char out[8]);

/* Season helpers, same pattern as the palette ones. config_resolve_colors()
 * fills in the season's default colors unless the user picked their own. */
bool config_parse_season(const char *value, SnowSeason *out);
const char *config_season_name(SnowSeason season);
void config_resolve_colors(Config *cfg);

#endif /* CONFIG_INTERNAL_H */
