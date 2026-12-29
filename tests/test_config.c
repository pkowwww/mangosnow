#include "mangosnow.h"
#include "test_util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_defaults(void)
{
    Config cfg;
    memset(&cfg, 0xff, sizeof(cfg));
    config_defaults(&cfg);

    TEST_CHECK_INT(cfg.count, 300);
    TEST_CHECK_NEAR(cfg.wind, 12.0, 0.0001);
    TEST_CHECK_NEAR(cfg.wind_gust, 8.0, 0.0001);
    TEST_CHECK_INT(cfg.fps, 60);
    TEST_CHECK_NEAR(cfg.melt, 300.0, 0.0001);
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_OVERLAY);
    TEST_CHECK_NEAR(cfg.rounding, 0.0, 0.0001);
    TEST_CHECK_INT(cfg.depth_layers, 3);
    TEST_CHECK(cfg.snowmen == false);
    TEST_CHECK_INT(cfg.colors.palette, SNOW_PALETTE_CLASSIC);
    TEST_CHECK_INT(cfg.colors.flake.r, 250);
    TEST_CHECK_INT(cfg.colors.pile_shadow.b, 182);
    TEST_CHECK(cfg.sparkles.enabled == true);
    TEST_CHECK_NEAR(cfg.sparkles.density, 1.0, 0.0001);
    TEST_CHECK(cfg.life.enabled == true);
    TEST_CHECK(cfg.life.wobble == true);
    TEST_CHECK(cfg.life.puffs == true);
    TEST_CHECK(cfg.life.cursor_trail == true);
    TEST_CHECK(cfg.pile_edges.enabled == true);
    TEST_CHECK_NEAR(cfg.pile_edges.irregularity, 0.35, 0.0001);
    TEST_CHECK(cfg.pile_motion.cursor_plow == true);
    TEST_CHECK(cfg.drifts.enabled == true);
    TEST_CHECK_NEAR(cfg.drifts.wind_threshold, 14.0, 0.0001);
}

static void test_new_overrides(void)
{
    Config cfg;
    config_defaults(&cfg);

    TEST_CHECK(config_apply_override(&cfg, "colors.palette = warm"));
    TEST_CHECK_INT(cfg.colors.palette, SNOW_PALETTE_WARM);
    TEST_CHECK_INT(cfg.colors.flake.r, 255);
    TEST_CHECK_INT(cfg.colors.flake.g, 244);
    TEST_CHECK_INT(cfg.colors.pile_shadow.r, 210);
    TEST_CHECK(config_apply_override(&cfg, "colors.flake = '#abc'"));
    TEST_CHECK_INT(cfg.colors.flake.r, 0xaa);
    TEST_CHECK_INT(cfg.colors.flake.g, 0xbb);
    TEST_CHECK_INT(cfg.colors.flake.b, 0xcc);
    TEST_CHECK_INT(cfg.colors.flake_accent.r, 255);
    TEST_CHECK(config_apply_override(&cfg, "colors.palette = custom"));
    TEST_CHECK_INT(cfg.colors.palette, SNOW_PALETTE_CUSTOM);
    TEST_CHECK_INT(cfg.colors.flake.r, 0xaa);

    TEST_CHECK(config_apply_override(&cfg, "sparkles.enabled = off"));
    TEST_CHECK(cfg.sparkles.enabled == false);
    TEST_CHECK(config_apply_override(&cfg, "sparkles.density = 99"));
    TEST_CHECK_NEAR(cfg.sparkles.density, 4.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "sparkles.intensity = 99"));
    TEST_CHECK_NEAR(cfg.sparkles.intensity, 2.5, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "pile_edges.irregularity = 99"));
    TEST_CHECK_NEAR(cfg.pile_edges.irregularity, 1.5, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "sparkles.size = 9"));
    TEST_CHECK_NEAR(cfg.sparkles.size, 4.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "life.enabled = false"));
    TEST_CHECK(config_apply_override(&cfg, "life.wobble = false"));
    TEST_CHECK(config_apply_override(&cfg, "life.puffs = false"));
    TEST_CHECK(config_apply_override(&cfg, "life.cursor_trail = false"));
    TEST_CHECK(config_apply_override(&cfg, "life.wobble_intensity = 9"));
    TEST_CHECK_NEAR(cfg.life.wobble_intensity, 3.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "pile_edges.enabled = false"));
    TEST_CHECK(cfg.pile_edges.enabled == false);
    TEST_CHECK(config_apply_override(&cfg, "pile_edges.overhang = 9"));
    TEST_CHECK_NEAR(cfg.pile_edges.overhang, 2.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "pile_edges.crest = 9"));
    TEST_CHECK_NEAR(cfg.pile_edges.crest, 1.5, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "pile_motion.cursor_plow = false"));
    TEST_CHECK(cfg.pile_motion.cursor_plow == false);

    TEST_CHECK(config_apply_override(&cfg, "drifts.enabled = false"));
    TEST_CHECK(cfg.drifts.enabled == false);
    TEST_CHECK(config_apply_override(&cfg, "drifts.height = 9"));
    TEST_CHECK_NEAR(cfg.drifts.height, 4.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "drifts.wind_threshold = 3"));
    TEST_CHECK_NEAR(cfg.drifts.wind_threshold, 3.0, 0.0001);
}

static void test_override_aliases_and_limits(void)
{
    Config cfg;
    config_defaults(&cfg);

    TEST_CHECK(config_apply_override(&cfg, " count = 42 "));
    TEST_CHECK_INT(cfg.count, 42);
    TEST_CHECK(config_apply_override(&cfg, "snowflakes=123"));
    TEST_CHECK_INT(cfg.count, 123);
    TEST_CHECK(config_apply_override(&cfg, "amount = 0"));
    TEST_CHECK_INT(cfg.count, 0);
    TEST_CHECK(config_apply_override(&cfg, "count = 999999"));
    TEST_CHECK_INT(cfg.count, MAX_FLAKES);

    TEST_CHECK(config_apply_override(&cfg, "wind = -25.5"));
    TEST_CHECK_NEAR(cfg.wind, -25.5, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "wind = 9999"));
    TEST_CHECK_NEAR(cfg.wind, 500.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "wind = -9999"));
    TEST_CHECK_NEAR(cfg.wind, -500.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "wind_gust = 2.5"));
    TEST_CHECK_NEAR(cfg.wind_gust, 2.5, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "gust = 0"));
    TEST_CHECK_NEAR(cfg.wind_gust, 0.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "gust = 9999"));
    TEST_CHECK_NEAR(cfg.wind_gust, 500.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "depth_layers = 1"));
    TEST_CHECK_INT(cfg.depth_layers, 1);
    TEST_CHECK(config_apply_override(&cfg, "depth_layers = 2"));
    TEST_CHECK_INT(cfg.depth_layers, 2);
    TEST_CHECK(config_apply_override(&cfg, "depth_layers = 3"));
    TEST_CHECK_INT(cfg.depth_layers, 3);
    TEST_CHECK(config_apply_override(&cfg, "depth_layers = 99"));
    TEST_CHECK_INT(cfg.depth_layers, 3);

    TEST_CHECK(config_apply_override(&cfg, "fps = 144"));
    TEST_CHECK_INT(cfg.fps, 144);
    TEST_CHECK(config_apply_override(&cfg, "fps = 1"));
    TEST_CHECK_INT(cfg.fps, 1);
    TEST_CHECK(config_apply_override(&cfg, "fps = 1000"));
    TEST_CHECK_INT(cfg.fps, 240);

    TEST_CHECK(config_apply_override(&cfg, "melt = 12.5"));
    TEST_CHECK_NEAR(cfg.melt, 12.5, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "melt_time = 0.5"));
    TEST_CHECK_NEAR(cfg.melt, 1.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "melt_seconds = 100000"));
    TEST_CHECK_NEAR(cfg.melt, 86400.0, 0.01);

    TEST_CHECK(config_apply_override(&cfg, "layer = background"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_BACKGROUND);
    TEST_CHECK(config_apply_override(&cfg, "layer = bg"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_BACKGROUND);
    TEST_CHECK(config_apply_override(&cfg, "layer = 1"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_BOTTOM);
    TEST_CHECK(config_apply_override(&cfg, "layer = 2"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_TOP);
    TEST_CHECK(config_apply_override(&cfg, "layer = top"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_TOP);
    TEST_CHECK(config_apply_override(&cfg, "layer = 3"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_OVERLAY);
    TEST_CHECK(config_apply_override(&cfg, "layer = overlay"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_OVERLAY);
    TEST_CHECK(config_apply_override(&cfg, "layer = 0"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_BACKGROUND);
    TEST_CHECK(config_apply_override(&cfg, "layer = bottom"));
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_BOTTOM);

    TEST_CHECK(config_apply_override(&cfg, "rounding = 12.5"));
    TEST_CHECK_NEAR(cfg.rounding, 12.5, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "corner_radius = 100"));
    TEST_CHECK_NEAR(cfg.rounding, 64.0, 0.0001);
    TEST_CHECK(config_apply_override(&cfg, "radius = 0"));
    TEST_CHECK_NEAR(cfg.rounding, 0.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "snowmen = on"));
    TEST_CHECK(cfg.snowmen == true);
    TEST_CHECK(config_apply_override(&cfg, "snowballs = off"));
    TEST_CHECK(cfg.snowmen == false);
    TEST_CHECK(config_apply_override(&cfg, "snowmen = true"));
    TEST_CHECK(cfg.snowmen == true);
    TEST_CHECK(config_apply_override(&cfg, "snowmen = false"));
    TEST_CHECK(cfg.snowmen == false);
    TEST_CHECK(config_apply_override(&cfg, "snowmen = yes"));
    TEST_CHECK(cfg.snowmen == true);
    TEST_CHECK(config_apply_override(&cfg, "snowmen = no"));
    TEST_CHECK(cfg.snowmen == false);
    TEST_CHECK(config_apply_override(&cfg, "snowmen = 1"));
    TEST_CHECK(cfg.snowmen == true);
    TEST_CHECK(config_apply_override(&cfg, "snowmen = 0"));
    TEST_CHECK(cfg.snowmen == false);

    TEST_CHECK(config_apply_override_where(&cfg, "count = 7", "--count"));
    TEST_CHECK_INT(cfg.count, 7);
}

static void test_presets(void)
{
    Config cfg;
    config_defaults(&cfg);
    cfg.fps = 144;
    cfg.layer = SNOW_LAYER_TOP;
    cfg.depth_layers = 2;
    cfg.snowmen = true;

    TEST_CHECK(config_apply_override(&cfg, "preset = calm"));
    TEST_CHECK_INT(cfg.count, 120);
    TEST_CHECK_NEAR(cfg.wind, 6.0, 0.0001);
    TEST_CHECK_NEAR(cfg.wind_gust, 3.0, 0.0001);
    TEST_CHECK_NEAR(cfg.melt, 600.0, 0.0001);
    TEST_CHECK_INT(cfg.fps, 144);
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_TOP);
    TEST_CHECK_INT(cfg.depth_layers, 2);
    TEST_CHECK(cfg.snowmen == true);

    TEST_CHECK(config_apply_override(&cfg, "preset = \"blizzard\""));
    TEST_CHECK_INT(cfg.count, 800);
    TEST_CHECK_NEAR(cfg.wind, 34.0, 0.0001);
    TEST_CHECK_NEAR(cfg.wind_gust, 22.0, 0.0001);
    TEST_CHECK_NEAR(cfg.melt, 150.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "wind = 5"));
    TEST_CHECK(config_apply_override(&cfg, "count = 42"));
    TEST_CHECK_NEAR(cfg.wind, 5.0, 0.0001);
    TEST_CHECK_INT(cfg.count, 42);
    TEST_CHECK_NEAR(cfg.melt, 150.0, 0.0001);

    TEST_CHECK(config_apply_override(&cfg, "preset = 'normal'"));
    TEST_CHECK_INT(cfg.count, 300);
    TEST_CHECK_NEAR(cfg.wind, 12.0, 0.0001);
    TEST_CHECK_NEAR(cfg.wind_gust, 8.0, 0.0001);
    TEST_CHECK_NEAR(cfg.melt, 300.0, 0.0001);
}

static void test_override_errors_leave_config_unchanged(void)
{
    Config cfg;
    config_defaults(&cfg);
    Config before = cfg;

    TEST_CHECK(!config_apply_override(&cfg, "count"));
    TEST_CHECK(!config_apply_override(&cfg, "=5"));
    TEST_CHECK(!config_apply_override(&cfg, "count="));
    TEST_CHECK(!config_apply_override(&cfg, "   =   "));
    TEST_CHECK(!config_apply_override(&cfg, "count=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "count=12x"));
    TEST_CHECK(!config_apply_override(&cfg, "count=5=6"));
    TEST_CHECK(!config_apply_override(&cfg, "count=999999999999999999999999999999"));
    TEST_CHECK(!config_apply_override(&cfg, "wind=nan"));
    TEST_CHECK(!config_apply_override(&cfg, "wind=inf"));
    TEST_CHECK(!config_apply_override(&cfg, "wind=abc"));
    TEST_CHECK(!config_apply_override(&cfg, "wind_gust=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "gust=nan"));
    TEST_CHECK(!config_apply_override(&cfg, "gust=abc"));
    TEST_CHECK(!config_apply_override(&cfg, "depth_layers=0"));
    TEST_CHECK(!config_apply_override(&cfg, "depth_layers=-2"));
    TEST_CHECK(!config_apply_override(&cfg, "depth_layers=abc"));
    TEST_CHECK(!config_apply_override(&cfg, "preset=storm"));
    TEST_CHECK(!config_apply_override(&cfg, "preset="));
    TEST_CHECK(!config_apply_override(&cfg, "preset=\"\""));
    TEST_CHECK(!config_apply_override(&cfg, "fps=0"));
    TEST_CHECK(!config_apply_override(&cfg, "fps=-5"));
    TEST_CHECK(!config_apply_override(&cfg, "fps=abc"));
    TEST_CHECK(!config_apply_override(&cfg, "melt=0"));
    TEST_CHECK(!config_apply_override(&cfg, "melt=-3"));
    TEST_CHECK(!config_apply_override(&cfg, "melt=abc"));
    TEST_CHECK(!config_apply_override(&cfg, "layer=middle"));
    TEST_CHECK(!config_apply_override(&cfg, "layer=4"));
    TEST_CHECK(!config_apply_override(&cfg, "rounding=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "rounding=nan"));
    TEST_CHECK(!config_apply_override(&cfg, "snowmen=maybe"));
    TEST_CHECK(!config_apply_override(&cfg, "unknown=1"));
    TEST_CHECK(!config_apply_override(&cfg, "COUNT=5"));
    TEST_CHECK(!config_apply_override(&cfg, "colors.palette=plasma"));
    TEST_CHECK(!config_apply_override(&cfg, "colors.flake=red"));
    TEST_CHECK(!config_apply_override(&cfg, "colors.flake=#12345"));
    TEST_CHECK(!config_apply_override(&cfg, "colors.nope=#ffffff"));
    TEST_CHECK(!config_apply_override(&cfg, "sparkles.enabled=maybe"));
    TEST_CHECK(!config_apply_override(&cfg, "sparkles.density=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "sparkles.speed=0"));
    TEST_CHECK(!config_apply_override(&cfg, "sparkles.intensity=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "life.enabled=perhaps"));
    TEST_CHECK(!config_apply_override(&cfg, "life.puff_intensity=-0.1"));
    TEST_CHECK(!config_apply_override(&cfg, "pile_edges.irregularity=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "pile_motion.cursor_plow=maybe"));
    TEST_CHECK(!config_apply_override(&cfg, "pile_motion.unknown=true"));
    TEST_CHECK(!config_apply_override(&cfg, "drifts.height=0"));
    TEST_CHECK(!config_apply_override(&cfg, "drifts.wind_threshold=-1"));
    TEST_CHECK(!config_apply_override(&cfg, "drifts.nope=1"));

    char long_pair[300];
    memset(long_pair, ' ', sizeof(long_pair) - 1);
    memcpy(long_pair, "count=1", 7);
    long_pair[sizeof(long_pair) - 1] = '\0';
    TEST_CHECK(!config_apply_override(&cfg, long_pair));
    TEST_CHECK(!config_apply_override_where(&cfg, "count=nope", "--count"));

    TEST_CHECK(memcmp(&cfg, &before, sizeof(cfg)) == 0);
}

static void test_load_file(void)
{
    char dir[] = "/tmp/mangosnow-test-cfg-XXXXXX";
    TEST_CHECK(mkdtemp(dir) != NULL);

    char path[1024];
    snprintf(path, sizeof(path), "%s/config.toml", dir);
    char missing[1024];
    snprintf(missing, sizeof(missing), "%s/missing", dir);

    Config cfg;
    config_defaults(&cfg);

    Config before = cfg;
    TEST_CHECK(config_load(&cfg, missing, false));
    TEST_CHECK(memcmp(&cfg, &before, sizeof(cfg)) == 0);
    TEST_CHECK(!config_load(&cfg, missing, true));
    TEST_CHECK(memcmp(&cfg, &before, sizeof(cfg)) == 0);

    TEST_CHECK(test_write_file(path,
        "# comment\n"
        "\n"
        "preset = \"blizzard\"\n"
        "  count = 250   # trailing comment\n"
        "wind = -7.5\n"
        "wind_gust = 4.5\n"
        "fps = 120\n"
        "melt = 60\n"
        "layer = \"top\"\n"
        "rounding = 8\n"
        "depth_layers = 2\n"
        "snowmen = true\n"
        "broken line without equals\n"
        "= missing key\n"
        "count = # empty value\n"
        "unknown = 1\n"
        "fps = 30\n"
        "\n"
        "[colors]\n"
        "palette = \"warm\"\n"
        "flake = \"#112233\"\n"
        "\n"
        "[sparkles]\n"
        "enabled = false\n"
        "density = 2.5\n"
        "intensity = 0.5\n"
        "speed = 1.25\n"
        "size = 1.5\n"
        "\n"
        "[life]\n"
        "enabled = true\n"
        "wobble = false\n"
        "puffs = false\n"
        "cursor_trail = false\n"
        "trail_intensity = 2\n"
        "\n"
        "[pile_edges]\n"
        "enabled = false\n"
        "irregularity = 0.75\n"
        "overhang = 1.25\n"
        "crest = 0.5\n"
        "\n"
        "[pile_motion]\n"
        "cursor_plow = false\n"
        "\n"
        "[drifts]\n"
        "enabled = false\n"
        "intensity = 2.25\n"
        "speed = 0.5\n"
        "wind_threshold = 21\n"
        "height = 1.75\n"));

    TEST_CHECK(config_load(&cfg, path, true));
    TEST_CHECK_INT(cfg.count, 250);
    TEST_CHECK_NEAR(cfg.wind, -7.5, 0.0001);
    TEST_CHECK_NEAR(cfg.wind_gust, 4.5, 0.0001);
    TEST_CHECK_INT(cfg.fps, 30);
    TEST_CHECK_NEAR(cfg.melt, 60.0, 0.0001);
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_TOP);
    TEST_CHECK_NEAR(cfg.rounding, 8.0, 0.0001);
    TEST_CHECK_INT(cfg.depth_layers, 2);
    TEST_CHECK(cfg.snowmen == true);
    TEST_CHECK_INT(cfg.colors.palette, SNOW_PALETTE_WARM);
    TEST_CHECK_INT(cfg.colors.flake.r, 0x11);
    TEST_CHECK_INT(cfg.colors.flake.g, 0x22);
    TEST_CHECK_INT(cfg.colors.flake.b, 0x33);
    TEST_CHECK_INT(cfg.colors.flake_accent.r, 255);
    TEST_CHECK_INT(cfg.colors.pile_light.g, 246);
    TEST_CHECK(cfg.sparkles.enabled == false);
    TEST_CHECK_NEAR(cfg.sparkles.density, 2.5, 0.0001);
    TEST_CHECK_NEAR(cfg.sparkles.intensity, 0.5, 0.0001);
    TEST_CHECK_NEAR(cfg.sparkles.speed, 1.25, 0.0001);
    TEST_CHECK_NEAR(cfg.sparkles.size, 1.5, 0.0001);
    TEST_CHECK(cfg.life.enabled == true);
    TEST_CHECK(cfg.life.wobble == false);
    TEST_CHECK(cfg.life.puffs == false);
    TEST_CHECK(cfg.life.cursor_trail == false);
    TEST_CHECK_NEAR(cfg.life.trail_intensity, 2.0, 0.0001);
    TEST_CHECK(cfg.pile_edges.enabled == false);
    TEST_CHECK_NEAR(cfg.pile_edges.irregularity, 0.75, 0.0001);
    TEST_CHECK_NEAR(cfg.pile_edges.overhang, 1.25, 0.0001);
    TEST_CHECK_NEAR(cfg.pile_edges.crest, 0.5, 0.0001);
    TEST_CHECK(cfg.pile_motion.cursor_plow == false);
    TEST_CHECK(cfg.drifts.enabled == false);
    TEST_CHECK_NEAR(cfg.drifts.intensity, 2.25, 0.0001);
    TEST_CHECK_NEAR(cfg.drifts.speed, 0.5, 0.0001);
    TEST_CHECK_NEAR(cfg.drifts.wind_threshold, 21.0, 0.0001);
    TEST_CHECK_NEAR(cfg.drifts.height, 1.75, 0.0001);

    TEST_CHECK(test_write_file(path, "count = 77\r\nsnowmen = off\r\n"));
    config_defaults(&cfg);
    TEST_CHECK(config_load(&cfg, path, false));
    TEST_CHECK_INT(cfg.count, 77);
    TEST_CHECK(cfg.snowmen == false);

    TEST_CHECK(test_write_file(path,
        "preset = 'calm'\n"
        "layer = 'background'\n"
        "[colors]\n"
        "palette = 'night'\n"));
    config_defaults(&cfg);
    TEST_CHECK(config_load(&cfg, path, false));
    TEST_CHECK_INT(cfg.count, 120);
    TEST_CHECK_INT(cfg.layer, SNOW_LAYER_BACKGROUND);
    TEST_CHECK_INT(cfg.colors.palette, SNOW_PALETTE_NIGHT);
    TEST_CHECK_INT(cfg.colors.pile_shadow.r, 105);

    unlink(path);
    rmdir(dir);
}

static void test_default_path(void)
{
    setenv("XDG_CONFIG_HOME", "/tmp/xdg-home", 1);
    setenv("HOME", "/home/tester", 1);
    TEST_CHECK_STR(config_default_path(), "/tmp/xdg-home/mangosnow/config.toml");

    unsetenv("XDG_CONFIG_HOME");
    TEST_CHECK_STR(config_default_path(), "/home/tester/.config/mangosnow/config.toml");

    setenv("XDG_CONFIG_HOME", "", 1);
    TEST_CHECK_STR(config_default_path(), "/home/tester/.config/mangosnow/config.toml");

    unsetenv("XDG_CONFIG_HOME");
    unsetenv("HOME");
    TEST_CHECK_STR(config_default_path(), ".config/mangosnow/config.toml");
}

static void test_bar_config(void)
{
    char xdg[] = "/tmp/mangosnow-test-xdg-XXXXXX";
    TEST_CHECK(mkdtemp(xdg) != NULL);
    setenv("XDG_CONFIG_HOME", xdg, 1);

    BarConfig bar;
    memset(&bar, 0xff, sizeof(bar));
    TEST_CHECK(!bar_config_load(&bar));
    TEST_CHECK(bar.valid == false);
    TEST_CHECK_INT(bar.height, 0);

    char waybar[1024];
    snprintf(waybar, sizeof(waybar), "%s/waybar", xdg);
    TEST_CHECK(test_make_dir(waybar));

    char jsonc[1200];
    char json[1200];
    char plain[1200];
    snprintf(jsonc, sizeof(jsonc), "%s/config.jsonc", waybar);
    snprintf(json, sizeof(json), "%s/config.json", waybar);
    snprintf(plain, sizeof(plain), "%s/config", waybar);

    TEST_CHECK(test_write_file(jsonc,
        "// leading comment\n"
        "{\n"
        "  /* block comment */\n"
        "  \"layer\": \"top\",\n"
        "  \"position\": \"bottom\",\n"
        "  \"height\": 42,\n"
        "  \"width\": 1920,\n"
        "  \"margin-top\": 5,\n"
        "  \"margin-bottom\": 6,\n"
        "  \"margin-left\": 7,\n"
        "  \"margin-right\": 8,\n"
        "  \"modules-left\": [\"foo\", \"bar\"],\n"
        "  \"nested\": { \"x\": 1, \"s\": \"a } b\" },\n"
        "  \"num\": 123,\n"
        "  \"flag\": true,\n"
        "  \"height2\": 10\n"
        "}\n"));
    TEST_CHECK(bar_config_load(&bar));
    TEST_CHECK(bar.valid == true);
    TEST_CHECK(bar.bottom == true);
    TEST_CHECK_INT(bar.height, 42);
    TEST_CHECK_INT(bar.width, 1920);
    TEST_CHECK_INT(bar.margin_top, 5);
    TEST_CHECK_INT(bar.margin_bottom, 6);
    TEST_CHECK_INT(bar.margin_left, 7);
    TEST_CHECK_INT(bar.margin_right, 8);

    TEST_CHECK(test_write_file(jsonc, "not json\n"));
    TEST_CHECK(test_write_file(json,
        "{\n"
        "  \"position\": \"top\",\n"
        "  \"height\": 33,\n"
        "  \"width\": -1,\n"
        "  \"margin-top\": 4001,\n"
        "  \"margin-bottom\": 4000\n"
        "}\n"));
    TEST_CHECK(bar_config_load(&bar));
    TEST_CHECK(bar.valid == true);
    TEST_CHECK(bar.bottom == false);
    TEST_CHECK_INT(bar.height, 33);
    TEST_CHECK_INT(bar.width, 0);
    TEST_CHECK_INT(bar.margin_top, 0);
    TEST_CHECK_INT(bar.margin_bottom, 4000);

    TEST_CHECK(test_write_file(jsonc, "still not json\n"));
    TEST_CHECK(test_write_file(json, "[not an object]\n"));
    TEST_CHECK(!bar_config_load(&bar));
    TEST_CHECK(bar.valid == false);
    TEST_CHECK_INT(bar.height, 0);

    unlink(jsonc);
    unlink(json);
    TEST_CHECK(test_write_file(plain,
        "// plain config\n"
        "{\"position\":\"bottom\",\"height\":1000,\"width\":10000,"
        "\"margin-left\":4000,\"margin-right\":4001,\"margin-top\":-2,"
        "\"nested\":{\"a\":[1,2,{\"b\":\"}\"}]},"
        "\"escaped\":\"a\\\"b\\\\c\"}\n"));
    TEST_CHECK(bar_config_load(&bar));
    TEST_CHECK(bar.valid == true);
    TEST_CHECK(bar.bottom == true);
    TEST_CHECK_INT(bar.height, 1000);
    TEST_CHECK_INT(bar.width, 10000);
    TEST_CHECK_INT(bar.margin_left, 4000);
    TEST_CHECK_INT(bar.margin_right, 0);
    TEST_CHECK_INT(bar.margin_top, 0);
    TEST_CHECK_INT(bar.margin_bottom, 0);

    TEST_CHECK(test_write_file(plain, "{}\n"));
    TEST_CHECK(bar_config_load(&bar));
    TEST_CHECK(bar.valid == true);
    TEST_CHECK(bar.bottom == false);
    TEST_CHECK_INT(bar.height, 30);
    TEST_CHECK_INT(bar.width, 0);

    TEST_CHECK(test_write_file(plain,
        "{\"height\":1001,\"width\":-5,\"margin-bottom\":4001}\n"));
    TEST_CHECK(bar_config_load(&bar));
    TEST_CHECK(bar.valid == true);
    TEST_CHECK_INT(bar.height, 30);
    TEST_CHECK_INT(bar.width, 0);
    TEST_CHECK_INT(bar.margin_bottom, 0);

    unlink(plain);
    unlink(jsonc);
    unlink(json);
    rmdir(waybar);
    test_remove_dir(xdg);
}

static bool capture_print(const Config *cfg, char *out, size_t cap)
{
    FILE *tmp = tmpfile();
    if (!tmp)
        return false;
    fflush(stdout);
    int saved = dup(fileno(stdout));
    if (saved < 0) {
        fclose(tmp);
        return false;
    }
    if (dup2(fileno(tmp), fileno(stdout)) < 0) {
        close(saved);
        fclose(tmp);
        return false;
    }
    config_print(cfg);
    fflush(stdout);
    dup2(saved, fileno(stdout));
    close(saved);
    rewind(tmp);
    size_t n = fread(out, 1, cap - 1, tmp);
    out[n] = '\0';
    fclose(tmp);
    return true;
}

static void test_print(void)
{
    char out[2048];
    Config cfg;
    config_defaults(&cfg);
    TEST_CHECK(capture_print(&cfg, out, sizeof(out)));
    TEST_CHECK_STR(out,
        "count = 300\n"
        "wind = 12\n"
        "wind_gust = 8\n"
        "fps = 60\n"
        "melt = 300\n"
        "layer = \"overlay\"\n"
        "rounding = 0\n"
        "depth_layers = 3\n"
        "snowmen = false\n"
        "\n"
        "[colors]\n"
        "palette = \"classic\"\n"
        "flake = \"#faf7f2\"\n"
        "flake_accent = \"#faf7f2\"\n"
        "pile_light = \"#faf7f2\"\n"
        "pile_shadow = \"#c6bfb6\"\n"
        "highlight = \"#fffdf5\"\n"
        "stream = \"#f5f3ee\"\n"
        "\n"
        "[sparkles]\n"
        "enabled = true\n"
        "density = 1\n"
        "intensity = 1\n"
        "speed = 1\n"
        "size = 1\n"
        "\n"
        "[life]\n"
        "enabled = true\n"
        "wobble = true\n"
        "wobble_intensity = 1\n"
        "puffs = true\n"
        "puff_intensity = 1\n"
        "cursor_trail = true\n"
        "trail_intensity = 1\n"
        "\n"
        "[pile_edges]\n"
        "enabled = true\n"
        "irregularity = 0.35\n"
        "overhang = 0.65\n"
        "crest = 0.35\n"
        "\n"
        "[pile_motion]\n"
        "cursor_plow = true\n"
        "\n"
        "[drifts]\n"
        "enabled = true\n"
        "intensity = 1\n"
        "speed = 1\n"
        "wind_threshold = 14\n"
        "height = 1\n");

    config_defaults(&cfg);
    TEST_CHECK(config_apply_override(&cfg, "count=5"));
    TEST_CHECK(config_apply_override(&cfg, "wind=-2.5"));
    TEST_CHECK(config_apply_override(&cfg, "wind_gust=3.5"));
    TEST_CHECK(config_apply_override(&cfg, "fps=30"));
    TEST_CHECK(config_apply_override(&cfg, "melt=1.5"));
    TEST_CHECK(config_apply_override(&cfg, "layer=top"));
    TEST_CHECK(config_apply_override(&cfg, "rounding=4.5"));
    TEST_CHECK(config_apply_override(&cfg, "depth_layers=2"));
    TEST_CHECK(config_apply_override(&cfg, "snowmen=on"));
    TEST_CHECK(config_apply_override(&cfg, "colors.palette=night"));
    TEST_CHECK(config_apply_override(&cfg, "colors.flake=#123456"));
    TEST_CHECK(config_apply_override(&cfg, "sparkles.enabled=false"));
    TEST_CHECK(config_apply_override(&cfg, "sparkles.density=2.5"));
    TEST_CHECK(config_apply_override(&cfg, "life.wobble=false"));
    TEST_CHECK(config_apply_override(&cfg, "life.trail_intensity=0"));
    TEST_CHECK(config_apply_override(&cfg, "pile_edges.overhang=1.5"));
    TEST_CHECK(config_apply_override(&cfg, "drifts.wind_threshold=20"));
    TEST_CHECK(capture_print(&cfg, out, sizeof(out)));
    TEST_CHECK_STR(out,
        "count = 5\n"
        "wind = -2.5\n"
        "wind_gust = 3.5\n"
        "fps = 30\n"
        "melt = 1.5\n"
        "layer = \"top\"\n"
        "rounding = 4.5\n"
        "depth_layers = 2\n"
        "snowmen = true\n"
        "\n"
        "[colors]\n"
        "palette = \"night\"\n"
        "flake = \"#123456\"\n"
        "flake_accent = \"#a0beff\"\n"
        "pile_light = \"#dee8f8\"\n"
        "pile_shadow = \"#697fa8\"\n"
        "highlight = \"#eef4ff\"\n"
        "stream = \"#bad0ff\"\n"
        "\n"
        "[sparkles]\n"
        "enabled = false\n"
        "density = 2.5\n"
        "intensity = 1\n"
        "speed = 1\n"
        "size = 1\n"
        "\n"
        "[life]\n"
        "enabled = true\n"
        "wobble = false\n"
        "wobble_intensity = 1\n"
        "puffs = true\n"
        "puff_intensity = 1\n"
        "cursor_trail = true\n"
        "trail_intensity = 0\n"
        "\n"
        "[pile_edges]\n"
        "enabled = true\n"
        "irregularity = 0.35\n"
        "overhang = 1.5\n"
        "crest = 0.35\n"
        "\n"
        "[pile_motion]\n"
        "cursor_plow = true\n"
        "\n"
        "[drifts]\n"
        "enabled = true\n"
        "intensity = 1\n"
        "speed = 1\n"
        "wind_threshold = 20\n"
        "height = 1\n");

    /* Printed output is valid TOML that reloads to the same config. */
    char dir[] = "/tmp/mangosnow-test-print-XXXXXX";
    TEST_CHECK(mkdtemp(dir) != NULL);
    char path[1024];
    snprintf(path, sizeof(path), "%s/config.toml", dir);
    TEST_CHECK(test_write_file(path, out));
    Config loaded;
    config_defaults(&loaded);
    TEST_CHECK(config_load(&loaded, path, true));
    TEST_CHECK(memcmp(&cfg, &loaded, sizeof(cfg)) == 0);
    unlink(path);
    rmdir(dir);
}

int main(void)
{
    test_defaults();
    test_new_overrides();
    test_override_aliases_and_limits();
    test_presets();
    test_override_errors_leave_config_unchanged();
    test_load_file();
    test_default_path();
    test_bar_config();
    test_print();
    return test_summary("test_config");
}
