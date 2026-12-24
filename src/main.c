#include "mangosnow.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static App *signal_app;

static void handle_signal(int sig)
{
    (void)sig;
    if (signal_app)
        signal_app->stop = 1;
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

#define MAX_OVERRIDES 64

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

    for (int i = 0; i < override_count; i++) {
        if (!config_apply_override(&app.cfg, overrides[i]))
            return 2;
    }

    if (print_config) {
        config_print(&app.cfg);
        return 0;
    }

    (void)bar_config_load(&app.bar_cfg);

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
