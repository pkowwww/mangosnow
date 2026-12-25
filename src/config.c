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

void config_defaults(Config *cfg)
{
    cfg->count = 300;
    cfg->wind = 12.0f;
    cfg->wind_gust = 8.0f;
    cfg->fps = 60;
    cfg->melt = 300.0f;
    cfg->layer = SNOW_LAYER_OVERLAY;
    cfg->rounding = 0.0f;
    cfg->depth_layers = 3;
    cfg->snowmen = false;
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

/* Applies one 'key = value' pair. 'where' is used as the location prefix in
 * error messages (e.g. "path/config:12" or "--set"). Returns true when the
 * value was applied. */
static bool option_set(Config *cfg, const char *key, const char *value, const char *where)
{
    long iv;
    float fv;

    if (strcmp(key, "preset") == 0) {
        if (!apply_preset(cfg, value)) {
            fprintf(stderr, "mangosnow: %s: invalid preset '%s' (expected calm, normal or blizzard)\n",
                    where, value);
            return false;
        }
    } else if (strcmp(key, "count") == 0 || strcmp(key, "snowflakes") == 0 ||
               strcmp(key, "amount") == 0) {
        if (!parse_long(value, &iv) || iv < 0) {
            fprintf(stderr, "mangosnow: %s: invalid count '%s'\n", where, value);
            return false;
        }
        cfg->count = iv > MAX_FLAKES ? MAX_FLAKES : (int)iv;
    } else if (strcmp(key, "wind") == 0) {
        if (!parse_float(value, &fv)) {
            fprintf(stderr, "mangosnow: %s: invalid wind '%s'\n", where, value);
            return false;
        }
        cfg->wind = fmaxf(-500.0f, fminf(500.0f, fv));
    } else if (strcmp(key, "wind_gust") == 0 || strcmp(key, "gust") == 0) {
        if (!parse_float(value, &fv) || fv < 0.0f) {
            fprintf(stderr, "mangosnow: %s: invalid wind_gust '%s'\n", where, value);
            return false;
        }
        cfg->wind_gust = fminf(500.0f, fv);
    } else if (strcmp(key, "depth_layers") == 0) {
        if (!parse_long(value, &iv) || iv < 1) {
            fprintf(stderr, "mangosnow: %s: invalid depth_layers '%s' (expected 1..3)\n",
                    where, value);
            return false;
        }
        cfg->depth_layers = iv > 3 ? 3 : (int)iv;
    } else if (strcmp(key, "fps") == 0) {
        if (!parse_long(value, &iv) || iv < 1) {
            fprintf(stderr, "mangosnow: %s: invalid fps '%s'\n", where, value);
            return false;
        }
        cfg->fps = iv > 240 ? 240 : (int)iv;
    } else if (strcmp(key, "melt") == 0 || strcmp(key, "melt_time") == 0 ||
               strcmp(key, "melt_seconds") == 0) {
        if (!parse_float(value, &fv) || fv <= 0.0f) {
            fprintf(stderr, "mangosnow: %s: invalid melt time '%s'\n", where, value);
            return false;
        }
        cfg->melt = fmaxf(1.0f, fminf(86400.0f, fv));
    } else if (strcmp(key, "layer") == 0) {
        SnowLayer layer;
        if (!parse_layer(value, &layer)) {
            fprintf(stderr, "mangosnow: %s: invalid layer '%s' (expected background, bottom, top or overlay)\n",
                    where, value);
            return false;
        }
        cfg->layer = layer;
    } else if (strcmp(key, "rounding") == 0 || strcmp(key, "corner_radius") == 0 ||
               strcmp(key, "radius") == 0) {
        if (!parse_float(value, &fv) || fv < 0.0f) {
            fprintf(stderr, "mangosnow: %s: invalid rounding '%s'\n", where, value);
            return false;
        }
        cfg->rounding = fminf(64.0f, fv);
    } else if (strcmp(key, "snowmen") == 0 || strcmp(key, "snowballs") == 0) {
        bool bv;
        if (!parse_bool(value, &bv)) {
            fprintf(stderr, "mangosnow: %s: invalid snowmen '%s' (expected on or off)\n",
                    where, value);
            return false;
        }
        cfg->snowmen = bv;
    } else {
        fprintf(stderr, "mangosnow: %s: unknown option '%s'\n", where, key);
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
    if (*key == '\0' || *value == '\0') {
        fprintf(stderr, "mangosnow: %s '%s': empty key or value\n", where, pair);
        return false;
    }
    return option_set(cfg, key, value, where);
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

    printf("count = %d\n", cfg->count);
    printf("wind = %g\n", (double)cfg->wind);
    printf("wind_gust = %g\n", (double)cfg->wind_gust);
    printf("fps = %d\n", cfg->fps);
    printf("melt = %g\n", (double)cfg->melt);
    printf("layer = %s\n",
           layer >= 0 && layer < (int)(sizeof(layer_names) / sizeof(layer_names[0]))
               ? layer_names[layer] : "overlay");
    printf("rounding = %g\n", (double)cfg->rounding);
    printf("depth_layers = %d\n", cfg->depth_layers);
    printf("snowmen = %s\n", cfg->snowmen ? "on" : "off");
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
    char where[1100];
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
        snprintf(where, sizeof(where), "%s:%d", path, line);
        option_set(cfg, key, value, where);
    }

    fclose(file);
    return true;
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
