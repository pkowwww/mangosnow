#ifndef CONFIG_INTERNAL_H
#define CONFIG_INTERNAL_H

#include "mangosnow.h"

#include <stdio.h>

bool config_option_set(Config *cfg, const char *path, const char *value, const char *where);
bool config_parse_toml_stream(Config *cfg, const char *path, FILE *file, bool strict);

/* Shared palette helpers used by defaults, the option parser and printing. */
bool config_parse_palette(const char *value, SnowPalette *out);
void config_set_palette(Config *cfg, SnowPalette palette);
const char *config_palette_name(SnowPalette palette);
void config_format_color(const SnowColor *c, char out[8]);

#endif /* CONFIG_INTERNAL_H */
