#include "config_internal.h"
#include "mangosnow.h"
#include "test_util.h"

#include <stdlib.h>
#include <string.h>

static void test_defaults(void)
{
    Config cfg;
    config_defaults(&cfg);
    TEST_CHECK_INT((int)cfg.season, (int)SEASON_SNOW);
    TEST_CHECK_NEAR(cfg.season_tune.fall, 1.0, 1e-6);
    TEST_CHECK_NEAR(cfg.season_tune.sway, 1.0, 1e-6);
    TEST_CHECK_NEAR(cfg.season_tune.spin, 1.0, 1e-6);
    TEST_CHECK(!cfg.colors.user_colors);
}

static void test_parse_season(void)
{
    SnowSeason season = SEASON_SNOW;
    TEST_CHECK(config_parse_season("leaves", &season));
    TEST_CHECK_INT((int)season, (int)SEASON_LEAVES);
    TEST_CHECK(config_parse_season("autumn", &season));
    TEST_CHECK_INT((int)season, (int)SEASON_LEAVES);
    TEST_CHECK(config_parse_season("spring", &season));
    TEST_CHECK_INT((int)season, (int)SEASON_PETALS);
    TEST_CHECK(config_parse_season("winter", &season));
    TEST_CHECK_INT((int)season, (int)SEASON_SNOW);
    TEST_CHECK(config_parse_season("snow", &season));
    TEST_CHECK_INT((int)season, (int)SEASON_SNOW);
    TEST_CHECK(!config_parse_season("summer", &season));
    TEST_CHECK_STR(config_season_name(SEASON_LEAVES), "leaves");
    TEST_CHECK_STR(config_season_name(SEASON_PETALS), "petals");
    TEST_CHECK_STR(config_season_name((SnowSeason)99), "snow");
}

static void test_option_set(void)
{
    Config cfg;
    config_defaults(&cfg);
    TEST_CHECK(config_option_set(&cfg, "season", "leaves", "test"));
    TEST_CHECK_INT((int)cfg.season, (int)SEASON_LEAVES);
    TEST_CHECK(config_option_set(&cfg, "season", "\"petals\"", "test"));
    TEST_CHECK_INT((int)cfg.season, (int)SEASON_PETALS);
    TEST_CHECK(!config_option_set(&cfg, "season", "summer", "test"));
    TEST_CHECK(!config_option_set(&cfg, "season", "", "test"));

    TEST_CHECK(config_option_set(&cfg, "season.fall", "0.5", "test"));
    TEST_CHECK_NEAR(cfg.season_tune.fall, 0.5, 1e-6);
    TEST_CHECK(config_option_set(&cfg, "season.sway", "2", "test"));
    TEST_CHECK_NEAR(cfg.season_tune.sway, 2.0, 1e-6);
    TEST_CHECK(config_option_set(&cfg, "season.spin", "1.5", "test"));
    TEST_CHECK_NEAR(cfg.season_tune.spin, 1.5, 1e-6);
    /* Out-of-range values are clamped, not rejected. */
    TEST_CHECK(config_option_set(&cfg, "season.fall", "9.0", "test"));
    TEST_CHECK_NEAR(cfg.season_tune.fall, 3.0, 1e-6);
    TEST_CHECK(!config_option_set(&cfg, "season.wobble", "1", "test"));
}

static void test_resolve_colors(void)
{
    /* A season without explicit colors gets the season palette. */
    Config cfg;
    config_defaults(&cfg);
    TEST_CHECK(config_option_set(&cfg, "season", "petals", "test"));
    config_resolve_colors(&cfg);
    TEST_CHECK_INT(cfg.colors.flake.r, 250);
    TEST_CHECK_INT(cfg.colors.flake.g, 208);
    TEST_CHECK_INT(cfg.colors.flake.b, 224);
    TEST_CHECK_INT(cfg.colors.pile_shadow.r, 210);

    /* An explicit palette wins over the season palette. */
    Config cfg2;
    config_defaults(&cfg2);
    TEST_CHECK(config_option_set(&cfg2, "season", "leaves", "test"));
    TEST_CHECK(config_option_set(&cfg2, "colors.palette", "night", "test"));
    config_resolve_colors(&cfg2);
    TEST_CHECK_INT(cfg2.colors.flake.r, 214);
    TEST_CHECK_INT(cfg2.colors.flake.g, 228);
    TEST_CHECK_INT(cfg2.colors.flake.b, 255);

    /* Explicit hex colors win too. */
    Config cfg3;
    config_defaults(&cfg3);
    TEST_CHECK(config_option_set(&cfg3, "colors.flake", "#102030", "test"));
    TEST_CHECK(config_option_set(&cfg3, "season", "leaves", "test"));
    config_resolve_colors(&cfg3);
    TEST_CHECK_INT(cfg3.colors.flake.r, 0x10);
    TEST_CHECK_INT(cfg3.colors.flake.g, 0x20);
    TEST_CHECK_INT(cfg3.colors.flake.b, 0x30);

    /* Snow keeps the classic palette. */
    Config cfg4;
    config_defaults(&cfg4);
    config_resolve_colors(&cfg4);
    TEST_CHECK_INT(cfg4.colors.flake.r, 250);
    TEST_CHECK_INT(cfg4.colors.flake.b, 242);
}

static void test_toml(void)
{
    const char *path = "/tmp/mangosnow_test_season.toml";
    TEST_CHECK(test_write_file(path,
                               "season = \"leaves\"\n"
                               "count = 100\n"
                               "[season]\n"
                               "fall = 0.5\n"
                               "sway = 2.0\n"));
    Config cfg;
    config_defaults(&cfg);
    TEST_CHECK(config_load(&cfg, path, true));
    TEST_CHECK_INT((int)cfg.season, (int)SEASON_LEAVES);
    TEST_CHECK_INT(cfg.count, 100);
    TEST_CHECK_NEAR(cfg.season_tune.fall, 0.5, 1e-6);
    TEST_CHECK_NEAR(cfg.season_tune.sway, 2.0, 1e-6);
    unlink(path);
}

static void test_scene_season(void)
{
    SnowScene scene;
    memset(&scene, 0, sizeof(scene));
    Config cfg;
    config_defaults(&cfg);
    snow_init(&scene, 800, 600, 100, 42);
    TEST_CHECK_INT(scene.count, 100);

    /* Syncing the same season is a no-op. */
    snow_set_season(&scene, &cfg);
    TEST_CHECK_INT((int)scene.season, (int)SEASON_SNOW);

    /* Switching to leaves re-parameterises every flake in place. */
    cfg.season = SEASON_LEAVES;
    cfg.season_tune.fall = 0.8f;
    snow_set_season(&scene, &cfg);
    TEST_CHECK_INT((int)scene.season, (int)SEASON_LEAVES);
    bool shapes_ok = true;
    bool land_ok = true;
    for (int i = 0; i < scene.count; i++) {
        if (scene.flakes[i].shape != SHAPE_LEAF)
            shapes_ok = false;
        if (scene.flakes[i].landed || scene.flakes[i].y < -200.0f ||
            scene.flakes[i].y > (float)scene.height + 200.0f)
            land_ok = false;
    }
    TEST_CHECK(shapes_ok);
    TEST_CHECK(land_ok);

    /* Falling back to snow restores the round shapes. */
    cfg.season = SEASON_SNOW;
    cfg.season_tune.fall = 1.0f;
    snow_set_season(&scene, &cfg);
    TEST_CHECK_INT((int)scene.season, (int)SEASON_SNOW);
    snow_free(&scene);
}

int main(void)
{
    test_defaults();
    test_parse_season();
    test_option_set();
    test_resolve_colors();
    test_toml();
    test_scene_season();
    return test_summary("season");
}
