#ifndef CONFIG_INTERNAL_H
#define CONFIG_INTERNAL_H

#include "mangosnow.h"

#include <stdio.h>

bool config_option_set(Config *cfg, const char *path, const char *value, const char *where);
bool config_parse_toml_stream(Config *cfg, const char *path, FILE *file);

#endif /* CONFIG_INTERNAL_H */
