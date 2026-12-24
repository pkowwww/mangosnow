#include "mangosnow.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static App *signal_app;

static void handle_signal(int sig)
{
    (void)sig;
    if (!signal_app)
        return;
    if (sig == SIGHUP)
        signal_app->reload = 1;
    else
        signal_app->stop = 1;
}

/* Re-reads the config file and applies live-changeable options. Snow scenes
 * keep their piles and snowmen; only the flake count is grown or shrunk. */
void app_reload_config(App *app)
{
    if (!app->reload)
        return;
    app->reload = 0;

    Config cfg;
    config_defaults(&cfg);
    if (!config_load(&cfg, app->config_path, app->explicit_config)) {
        fprintf(stderr, "mangosnow: reload failed, keeping previous configuration\n");
        return;
    }
    for (int i = 0; i < app->config_override_count; i++) {
        if (!config_apply_override(&cfg, app->config_overrides[i])) {
            fprintf(stderr, "mangosnow: reload failed, keeping previous configuration\n");
            return;
        }
    }
    (void)bar_config_load(&app->bar_cfg);

    Config old = app->cfg;
    if (cfg.layer != old.layer) {
        fprintf(stderr, "mangosnow: reload: 'layer' change requires a restart\n");
        cfg.layer = old.layer;
    }
    app->cfg = cfg;

    if (cfg.count != old.count || app->debug)
        fprintf(stderr, "mangosnow: config reloaded (count %d -> %d, wind %g -> %g, fps %d -> %d, melt %g -> %g, rounding %g -> %g, snowmen %s)\n",
                old.count, cfg.count,
                (double)old.wind, (double)cfg.wind,
                old.fps, cfg.fps,
                (double)old.melt, (double)cfg.melt,
                (double)old.rounding, (double)cfg.rounding,
                cfg.snowmen ? "on" : "off");

    for (int i = 0; i < app->output_count; i++) {
        Output *o = app->outputs[i];
        if (cfg.count != old.count)
            snow_set_count(&o->snow, cfg.count);
        render_mark_all_dirty(o);
    }
    refresh_snow_clients(app);
    config_watch_mark_applied(&app->cfg_watch);
}

static void print_usage(FILE *out, const char *argv0)
{
    fprintf(out,
            "Usage: %s [OPTIONS]\n"
            "\n"
            "Options:\n"
            "  --config PATH   Read configuration from PATH\n"
            "  --set KEY=VALUE Override a configuration option (repeatable)\n"
            "  --print-config  Print the effective configuration and exit\n"
            "  --debug         Print diagnostics to stderr\n"
            "  -h, --help      Show this help\n"
            "  -v, --version   Show version\n"
            "\n"
            "Configuration keys: count, wind, fps, melt, layer, rounding, snowmen.\n"
            "Default file: ~/.config/mangosnow/config\n",
            argv0);
}

#define MAX_OVERRIDES MAX_CONFIG_OVERRIDES

int main(int argc, char **argv)
{
    const char *config_path = NULL;
    const char *overrides[MAX_OVERRIDES];
    int override_count = 0;
    bool explicit_config = false;
    bool debug = false;
    bool print_config = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "mangosnow: --config requires a path\n");
                return 2;
            }
            config_path = argv[++i];
            explicit_config = true;
        } else if (strncmp(argv[i], "--config=", 9) == 0) {
            config_path = argv[i] + 9;
            explicit_config = true;
        } else if (strcmp(argv[i], "--set") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "mangosnow: --set requires KEY=VALUE\n");
                return 2;
            }
            if (override_count == MAX_OVERRIDES) {
                fprintf(stderr, "mangosnow: too many --set options (max %d)\n", MAX_OVERRIDES);
                return 2;
            }
            overrides[override_count++] = argv[++i];
        } else if (strncmp(argv[i], "--set=", 6) == 0) {
            if (override_count == MAX_OVERRIDES) {
                fprintf(stderr, "mangosnow: too many --set options (max %d)\n", MAX_OVERRIDES);
                return 2;
            }
            overrides[override_count++] = argv[i] + 6;
        } else if (strcmp(argv[i], "--print-config") == 0) {
            print_config = true;
        } else if (strcmp(argv[i], "--debug") == 0) {
            debug = true;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage(stdout, argv[0]);
            return 0;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("mangosnow %s\n", VERSION);
            return 0;
        } else {
            fprintf(stderr, "mangosnow: unknown option '%s'\n", argv[i]);
            print_usage(stderr, argv[0]);
            return 2;
        }
    }

    App app;
    memset(&app, 0, sizeof(app));
    config_defaults(&app.cfg);
    app.debug = debug;

    if (!config_path)
        config_path = config_default_path();
    if (!config_load(&app.cfg, config_path, explicit_config))
        return 1;
    snprintf(app.config_path, sizeof(app.config_path), "%s", config_path);
    app.explicit_config = explicit_config;

    for (int i = 0; i < override_count; i++) {
        if (!config_apply_override(&app.cfg, overrides[i]))
            return 2;
        app.config_overrides[i] = overrides[i];
    }
    app.config_override_count = override_count;

    if (print_config) {
        config_print(&app.cfg);
        return 0;
    }
    (void)bar_config_load(&app.bar_cfg);
    config_watch_init(&app.cfg_watch, app.config_path);
    if (app.debug && app.cfg_watch.fd >= 0)
        fprintf(stderr, "mangosnow: watching config '%s' for changes\n", app.config_path);

    render_init();
    if (!sprites_init(&app.sprites)) {
        fprintf(stderr, "mangosnow: failed to pre-render sprites\n");
        return 1;
    }

    signal_app = &app;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    if (wayland_init(&app) < 0) {
        wayland_shutdown(&app);
        sprites_free(&app.sprites);
        return 1;
    }
    if (wayland_reconcile_outputs(&app) < 0) {
        wayland_shutdown(&app);
        sprites_free(&app.sprites);
        return 1;
    }
    if (app.output_count == 0)
        fprintf(stderr, "mangosnow: no matching Wayland outputs for mango monitors\n");

    wayland_run(&app);
    wayland_shutdown(&app);
    sprites_free(&app.sprites);
    return 0;
}
