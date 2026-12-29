#include "snow_internal.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static bool flakes_finite(const SnowScene *scene)
{
    for (int i = 0; i < scene->count; i++) {
        const Flake *f = &scene->flakes[i];
        if (!isfinite(f->x) || !isfinite(f->y) || !isfinite(f->vx) ||
            !isfinite(f->vy) || !isfinite(f->radius) || !isfinite(f->alpha) ||
            !isfinite(f->fall) || f->radius <= 0.0f)
            return false;
    }
    return true;
}

static bool flakes_layers_sorted(const SnowScene *scene)
{
    for (int i = 1; i < scene->count; i++) {
        if (scene->flakes[i].layer < scene->flakes[i - 1].layer)
            return false;
    }
    return true;
}

static void test_rng(void)
{
    uint64_t a = 12345;
    uint64_t b = 12345;
    float first = rng_unit(&a);
    TEST_CHECK(first >= 0.0f && first < 1.0f);
    a = 12345;
    for (int i = 0; i < 200; i++) {
        float va = rng_unit(&a);
        float vb = rng_unit(&b);
        TEST_CHECK(va >= 0.0f && va < 1.0f);
        TEST_CHECK(va == vb);
    }

    uint64_t c = 54321;
    TEST_CHECK(rng_unit(&c) != first);

    uint64_t range_state = 99;
    for (int i = 0; i < 100; i++) {
        float v = rng_range(&range_state, -3.0f, 7.0f);
        TEST_CHECK(v >= -3.0f && v <= 7.0f);
    }

    TEST_CHECK_NEAR(clamp_f(5.0f, 0.0f, 4.0f), 4.0f, 0.0001);
    TEST_CHECK_NEAR(clamp_f(-1.0f, 0.0f, 4.0f), 0.0f, 0.0001);
    TEST_CHECK_NEAR(clamp_f(2.0f, 0.0f, 4.0f), 2.0f, 0.0001);

    TEST_CHECK_NEAR(noise3(1.25f, -2.5f, 0.75f), noise3(1.25f, -2.5f, 0.75f), 0.0001);
    float n = noise3(1.25f, -2.5f, 0.75f);
    TEST_CHECK(n >= -1.0f && n <= 1.0f);
}

static void test_wind(void)
{
    Config cfg;
    config_defaults(&cfg);
    cfg.wind = -9.5f;
    cfg.wind_gust = 0.0f;
    TEST_CHECK_NEAR(snow_wind_at(&cfg, 0.0f), -9.5, 0.0001);
    TEST_CHECK_NEAR(snow_wind_at(&cfg, 123.4f), -9.5, 0.0001);

    cfg.wind = 12.0f;
    cfg.wind_gust = 8.0f;
    bool varied = false;
    for (int i = 0; i < 200; i++) {
        float t = (float)i * 0.25f;
        float w = snow_wind_at(&cfg, t);
        TEST_CHECK(w >= 12.0f - 8.0f - 0.001f);
        TEST_CHECK(w <= 12.0f + 8.0f + 0.001f);
        if (fabsf(w - 12.0f) > 0.01f)
            varied = true;
    }
    TEST_CHECK(varied);
    TEST_CHECK_NEAR(snow_wind_at(&cfg, 7.5f), snow_wind_at(&cfg, 7.5f), 0.0001);
}

static void test_pile_geometry(void)
{
    float bins[3] = { 1.0f, 2.0f, 4.0f };
    float shown[3] = { 0.0f, 0.0f, 0.0f };
    uint8_t open[3] = { 1, 0, 1 };
    Pile p;
    memset(&p, 0, sizeof(p));
    p.key = 1;
    p.x = 0.0f;
    p.y = 100.0f;
    p.width = 12.0f;
    p.max_height = 12.0f;
    p.count = 3;
    p.bins = bins;
    p.open = open;
    p.shown_bins = shown;
    p.seg_count = 2;
    p.seg_s[0] = 0.0f;
    p.seg_e[0] = 4.0f;
    p.seg_s[1] = 8.0f;
    p.seg_e[1] = 12.0f;

    TEST_CHECK_INT(pile_bin_at(&p, 0.0f), 0);
    TEST_CHECK_INT(pile_bin_at(&p, 3.9f), 0);
    TEST_CHECK_INT(pile_bin_at(&p, 4.0f), 1);
    TEST_CHECK_INT(pile_bin_at(&p, 11.9f), 2);
    TEST_CHECK_INT(pile_bin_at(&p, 12.0f), -1);
    TEST_CHECK_INT(pile_bin_at(&p, -0.1f), -1);

    TEST_CHECK(snow_pile_open_at(&p, 0.0f));
    TEST_CHECK(!snow_pile_open_at(&p, 4.0f));
    TEST_CHECK(snow_pile_open_at(&p, 8.0f));
    TEST_CHECK(!snow_pile_open_at(&p, 12.0f));
    TEST_CHECK(!snow_pile_open_at(&p, -1.0f));

    TEST_CHECK_NEAR(snow_pile_height_at(&p, 0.0f), 0.5, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 2.0f), 1.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 4.0f), 1.5, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 6.0f), 2.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 10.0f), 4.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 12.0f), 2.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, -2.0f), 0.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 16.0f), 0.0, 0.0001);

    p.key = 0;
    TEST_CHECK_NEAR(snow_pile_height_at(&p, -4.0f), 1.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 0.0f), 1.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 6.0f), 2.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 12.0f), 4.0, 0.0001);
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 100.0f), 4.0, 0.0001);

    p.count = 0;
    TEST_CHECK_NEAR(snow_pile_height_at(&p, 0.0f), 0.0, 0.0001);
    TEST_CHECK(!snow_pile_open_at(&p, 0.0f));
}

static void test_pile_deposit(void)
{
    float bins[10] = { 0 };
    float shown[10] = { 0 };
    uint8_t open[10];
    uint8_t cut[10] = { 0 };
    cut[5] = 1;
    memset(open, 1, sizeof(open));
    Pile p;
    memset(&p, 0, sizeof(p));
    p.key = 1;
    p.x = 100.0f;
    p.y = 100.0f;
    p.width = 40.0f;
    p.max_height = 12.0f;
    p.count = 10;
    p.bins = bins;
    p.open = open;
    p.shown_bins = shown;
    p.cut = cut;

    pile_deposit(&p, 120.0f, 16.0f);
    TEST_CHECK_INT(cut[5], 0);
    TEST_CHECK_NEAR(bins[5], 0.96, 0.0001);
    TEST_CHECK_NEAR(bins[4], 0.80, 0.0001);
    TEST_CHECK_NEAR(bins[6], 0.80, 0.0001);
    TEST_CHECK_NEAR(bins[3], 0.48, 0.0001);
    TEST_CHECK_NEAR(bins[7], 0.48, 0.0001);
    TEST_CHECK_NEAR(bins[2], 0.24, 0.0001);
    TEST_CHECK_NEAR(bins[8], 0.24, 0.0001);
    TEST_CHECK_NEAR(bins[0], 0.0, 0.000001);
    TEST_CHECK_NEAR(bins[1], 0.0, 0.000001);
    TEST_CHECK_NEAR(bins[9], 0.0, 0.000001);

    memset(bins, 0, sizeof(bins));
    open[5] = 0;
    pile_deposit(&p, 120.0f, 16.0f);
    TEST_CHECK_NEAR(bins[5], 0.0, 0.000001);
    TEST_CHECK_NEAR(bins[4], 0.80, 0.0001);
    TEST_CHECK_NEAR(bins[6], 0.80, 0.0001);

    memset(bins, 0, sizeof(bins));
    memset(open, 1, sizeof(open));
    pile_deposit(&p, 50.0f, 16.0f);
    pile_deposit(&p, 140.0f, 16.0f);
    for (int i = 0; i < 10; i++)
        TEST_CHECK_NEAR(bins[i], 0.0, 0.000001);

    p.max_height = 0.0f;
    pile_deposit(&p, 120.0f, 16.0f);
    TEST_CHECK_NEAR(bins[5], 0.0, 0.000001);

    p.max_height = 0.5f;
    memset(bins, 0, sizeof(bins));
    pile_deposit(&p, 120.0f, 1000.0f);
    for (int i = 0; i < 10; i++)
        TEST_CHECK(bins[i] <= 0.5f + 0.000001f);
    TEST_CHECK(bins[5] > 0.4f);
}

static void test_pile_update(void)
{
    SnowScene scene;
    memset(&scene, 0, sizeof(scene));

    float bins[4] = { 5.0f, 5.0f, 5.0f, 5.0f };
    float shown[4] = { 0 };
    uint8_t open[4] = { 1, 1, 1, 1 };
    uint8_t cut[4] = { 0, 0, 0, 0 };
    Pile p;
    memset(&p, 0, sizeof(p));
    p.key = 0;
    p.x = 0.0f;
    p.y = 100.0f;
    p.width = 16.0f;
    p.max_height = 12.0f;
    p.count = 4;
    p.bins = bins;
    p.open = open;
    p.shown_bins = shown;
    p.cut = cut;

    pile_update(&scene, &p, 1.0f / 30.0f, 0.0, 0.0f, 300.0f);
    for (int i = 0; i < 4; i++) {
        TEST_CHECK(bins[i] < 5.0f);
        TEST_CHECK(bins[i] > 4.9f);
    }

    bins[0] = 1.0f;
    bins[1] = 2.0f;
    bins[2] = 1.0f;
    bins[3] = 1.0f;
    pile_update(&scene, &p, 1.0f / 30.0f, 0.0, 0.0f, 300.0f);
    TEST_CHECK(bins[0] > 0.99f && bins[0] < 1.01f);
    TEST_CHECK(bins[1] > 1.99f && bins[1] < 2.01f);
    TEST_CHECK(bins[2] > 0.99f && bins[2] < 1.01f);

    bins[0] = 5.0f;
    bins[1] = 0.0f;
    bins[2] = 5.0f;
    bins[3] = 5.0f;
    pile_update(&scene, &p, 1.0f / 30.0f, 0.0, 0.0f, 300.0f);
    TEST_CHECK_NEAR(bins[1], 0.0f, 0.000001);
    TEST_CHECK(bins[0] > 4.9f && bins[0] < 5.01f);
    TEST_CHECK(bins[2] > 4.9f && bins[2] < 5.01f);

    cut[1] = 1;
    pile_update(&scene, &p, 1.0f / 30.0f, 0.0, 1.0f, 300.0f);
    TEST_CHECK_NEAR(bins[1], 0.0f, 0.000001);

    bins[0] = 6.0f;
    bins[1] = 5.0f;
    bins[2] = 5.0f;
    cut[1] = 1;
    pile_update(&scene, &p, 1.0f / 30.0f, 0.0, 1.0f, 300.0f);
    TEST_CHECK(bins[1] >= 4.98f && bins[1] <= 5.01f);
    TEST_CHECK(bins[0] >= 5.98f);
    TEST_CHECK(bins[2] >= 4.98f);
    cut[1] = 0;

    memset(bins, 0, sizeof(bins));
    pile_update(&scene, &p, 1.0f, 0.0, 0.0f, 1.0f);
    for (int i = 0; i < 4; i++)
        TEST_CHECK_NEAR(bins[i], 0.0, 0.000001);

    p.key = 1;
    bins[0] = 5.0f;
    bins[1] = 5.0f;
    bins[2] = 5.0f;
    bins[3] = 5.0f;
    open[0] = 0;
    open[1] = 1;
    open[2] = 1;
    open[3] = 1;
    pile_update(&scene, &p, 1.0f / 30.0f, 0.0, 0.0f, 300.0f);
    TEST_CHECK_NEAR(bins[0], 0.0, 0.000001);
    TEST_CHECK(bins[1] > 0.0f && bins[1] <= 5.0f);

    p.key = 0;
    for (int i = 0; i < 4; i++) {
        open[i] = 1;
        bins[i] = 0.0f;
    }
    pile_update(&scene, &p, 1.0f / 30.0f, 1.5, 1.0f, 300.0f);
    for (int i = 0; i < 4; i++) {
        TEST_CHECK(bins[i] > 0.0f);
        TEST_CHECK(bins[i] <= p.max_height + 0.0001f);
    }
}

static void test_lifecycle_and_count(void)
{
    SnowScene empty;
    snow_init(&empty, 320, 200, 0, 123);
    TEST_CHECK_INT(empty.width, 320);
    TEST_CHECK_INT(empty.height, 200);
    TEST_CHECK_INT(empty.count, 0);
    TEST_CHECK(empty.flakes == NULL);
    TEST_CHECK(empty.rng != 0);
    snow_free(&empty);

    snow_init(&empty, 320, 200, 0, 0);
    TEST_CHECK(empty.rng != 0);
    snow_set_count(&empty, 5);
    TEST_CHECK_INT(empty.count, 5);
    TEST_CHECK(empty.flakes != NULL);
    TEST_CHECK(flakes_finite(&empty));
    TEST_CHECK(flakes_layers_sorted(&empty));
    snow_free(&empty);
    TEST_CHECK(empty.flakes == NULL);
    TEST_CHECK_INT(empty.count, 0);

    SnowScene scene;
    snow_init(&scene, 640, 480, 60, 7);
    TEST_CHECK_INT(scene.count, 60);
    TEST_CHECK_INT(scene.depth_layers, 3);
    TEST_CHECK(scene.flakes != NULL);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(flakes_layers_sorted(&scene));

    Flake saved[20];
    memcpy(saved, scene.flakes, sizeof(saved));
    snow_set_count(&scene, 20);
    TEST_CHECK_INT(scene.count, 20);
    TEST_CHECK(memcmp(saved, scene.flakes, sizeof(saved)) == 0);

    snow_set_count(&scene, 100);
    TEST_CHECK_INT(scene.count, 100);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(flakes_layers_sorted(&scene));

    snow_set_count(&scene, -5);
    TEST_CHECK_INT(scene.count, 0);
    snow_set_count(&scene, 10);
    TEST_CHECK_INT(scene.count, 10);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(flakes_layers_sorted(&scene));

    snow_free(&scene);

    SnowScene invalid;
    snow_init(&invalid, 0, 0, 10, 1);
    TEST_CHECK_INT(invalid.count, 10);
    snow_set_count(&invalid, 20);
    TEST_CHECK_INT(invalid.count, 10);
    snow_free(&invalid);
}

static void test_depth_layers(void)
{
    SnowScene scene;
    snow_init(&scene, 640, 480, 300, 42);
    TEST_CHECK_INT(scene.depth_layers, 3);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(flakes_layers_sorted(&scene));

    snow_set_depth_layers(&scene, 1);
    TEST_CHECK_INT(scene.depth_layers, 1);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(flakes_layers_sorted(&scene));
    for (int i = 0; i < scene.count; i++)
        TEST_CHECK_INT(scene.flakes[i].layer, 1);

    snow_set_count(&scene, 400);
    TEST_CHECK_INT(scene.count, 400);
    for (int i = 0; i < scene.count; i++)
        TEST_CHECK_INT(scene.flakes[i].layer, 1);
    snow_set_count(&scene, 300);

    snow_set_depth_layers(&scene, 2);
    TEST_CHECK_INT(scene.depth_layers, 2);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(flakes_layers_sorted(&scene));
    bool saw_far = false;
    bool saw_near = false;
    for (int i = 0; i < scene.count; i++) {
        int layer = scene.flakes[i].layer;
        TEST_CHECK(layer == 0 || layer == 2);
        if (layer == 0)
            saw_far = true;
        if (layer == 2)
            saw_near = true;
    }
    TEST_CHECK(saw_far && saw_near);

    snow_set_depth_layers(&scene, 3);
    TEST_CHECK_INT(scene.depth_layers, 3);
    TEST_CHECK(flakes_layers_sorted(&scene));
    bool saw_middle = false;
    for (int i = 0; i < scene.count; i++) {
        if (scene.flakes[i].layer == 1)
            saw_middle = true;
    }
    TEST_CHECK(saw_middle);

    snow_set_depth_layers(&scene, 99);
    TEST_CHECK_INT(scene.depth_layers, 3);
    snow_set_depth_layers(&scene, 0);
    TEST_CHECK_INT(scene.depth_layers, 1);
    snow_free(&scene);
}

static void test_step_determinism_and_bounds(void)
{
    Config cfg;
    config_defaults(&cfg);

    SnowScene a;
    SnowScene b;
    SnowScene c;
    snow_init(&a, 640, 480, 150, 99);
    snow_init(&b, 640, 480, 150, 99);
    snow_init(&c, 640, 480, 150, 100);

    TEST_CHECK(a.flakes != NULL && b.flakes != NULL && c.flakes != NULL);
    if (!a.flakes || !b.flakes || !c.flakes) {
        snow_free(&a);
        snow_free(&b);
        snow_free(&c);
        return;
    }

    TEST_CHECK(memcmp(a.flakes, b.flakes, (size_t)a.count * sizeof(Flake)) == 0);
    TEST_CHECK(memcmp(a.flakes, c.flakes, (size_t)a.count * sizeof(Flake)) != 0);

    for (int step = 0; step < 600; step++) {
        double time = (double)step * FIXED_DT;
        snow_step(&a, &cfg, (float)FIXED_DT, time);
        snow_step(&b, &cfg, (float)FIXED_DT, time);
        snow_step(&c, &cfg, (float)FIXED_DT, time);
    }

    TEST_CHECK(memcmp(a.flakes, b.flakes, (size_t)a.count * sizeof(Flake)) == 0);
    TEST_CHECK(flakes_finite(&a));
    TEST_CHECK(flakes_finite(&c));
    for (int i = 0; i < a.count; i++) {
        const Flake *f = &a.flakes[i];
        TEST_CHECK(f->x >= -MARGIN - 0.01f);
        TEST_CHECK(f->x <= 640.0f + MARGIN + 0.01f);
        TEST_CHECK(f->y >= -TOP_SPAWN - 1.0f);
        TEST_CHECK(f->y <= 480.0f + MARGIN + 1.0f);
    }

    snow_free(&a);
    snow_free(&b);
    snow_free(&c);
}

static void test_resize(void)
{
    SnowScene scene;
    snow_init(&scene, 640, 480, 80, 3);
    TEST_CHECK(scene.flakes != NULL);
    if (!scene.flakes) {
        snow_free(&scene);
        return;
    }

    scene.flakes[0].x = -500.0f;
    scene.flakes[0].prev_x = -500.0f;
    scene.flakes[1].x = 1000.0f;
    scene.flakes[1].prev_x = 1000.0f;
    scene.flakes[2].y = 1000.0f;
    scene.flakes[2].prev_y = 1000.0f;

    snow_resize(&scene, 320, 240);
    TEST_CHECK_INT(scene.width, 320);
    TEST_CHECK_INT(scene.height, 240);
    TEST_CHECK(flakes_finite(&scene));
    TEST_CHECK(scene.flakes[0].x >= -MARGIN);
    TEST_CHECK(scene.flakes[0].x <= 320.0f + MARGIN);
    TEST_CHECK(scene.flakes[1].x >= -MARGIN);
    TEST_CHECK(scene.flakes[1].x <= 320.0f + MARGIN);
    TEST_CHECK(scene.flakes[2].y < 0.0f);
    TEST_CHECK(scene.flakes[2].y >= -TOP_SPAWN - 1.0f);
    for (int i = 0; i < scene.count; i++) {
        TEST_CHECK(scene.flakes[i].x >= -MARGIN - 0.01f);
        TEST_CHECK(scene.flakes[i].x <= 320.0f + MARGIN + 0.01f);
        TEST_CHECK(scene.flakes[i].y <= 240.0f + MARGIN + 0.01f);
    }

    snow_resize(&scene, 0, 100);
    TEST_CHECK_INT(scene.width, 320);
    TEST_CHECK_INT(scene.height, 240);
    snow_resize(&scene, 320, -5);
    TEST_CHECK_INT(scene.width, 320);
    TEST_CHECK_INT(scene.height, 240);

    snow_free(&scene);
}

static ClientInfo make_client(int id, const char *monitor, int x, int y, int w, int h)
{
    ClientInfo c;
    memset(&c, 0, sizeof(c));
    c.id = id;
    snprintf(c.monitor, sizeof(c.monitor), "%s", monitor);
    c.x = x;
    c.y = y;
    c.width = w;
    c.height = h;
    c.visible = true;
    return c;
}

static void test_clients_and_piles(void)
{
    SnowScene scene;
    snow_init(&scene, 800, 600, 20, 5);
    TEST_CHECK(scene.flakes != NULL);

    snow_set_clients(&scene, NULL, 0, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK_INT(scene.pile_count, 1);
    Pile *ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (ground) {
        TEST_CHECK(ground->present);
        TEST_CHECK_NEAR(ground->x, 0.0, 0.0001);
        TEST_CHECK_NEAR(ground->y, 600.0, 0.0001);
        TEST_CHECK_NEAR(ground->width, 800.0, 0.0001);
        TEST_CHECK_INT(ground->count, 200);
        TEST_CHECK(snow_pile_open_at(ground, 400.0f));
    }

    ClientInfo c = make_client(7, "DP-1", 100, 500, 200, 100);
    snow_set_clients(&scene, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK_INT(scene.pile_count, 2);
    ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (ground) {
        TEST_CHECK(!snow_pile_open_at(ground, 150.0f));
        TEST_CHECK(snow_pile_open_at(ground, 50.0f));
        TEST_CHECK(snow_pile_open_at(ground, 300.0f));
    }
    Pile *cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK(cp->present);
        TEST_CHECK_NEAR(cp->x, 100.0, 0.0001);
        TEST_CHECK_NEAR(cp->y, 500.0, 0.0001);
        TEST_CHECK_NEAR(cp->width, 200.0, 0.0001);
        TEST_CHECK_INT(cp->count, 50);
        TEST_CHECK(snow_pile_open_at(cp, 100.0f));
        TEST_CHECK(snow_pile_open_at(cp, 299.0f));
        TEST_CHECK(!snow_pile_open_at(cp, 300.0f));
        TEST_CHECK(!snow_pile_open_at(cp, 99.0f));
    }
    TEST_CHECK(find_pile(&scene, BAR_PILE_KEY) == NULL);

    ClientInfo hidden = make_client(8, "DP-1", 400, 500, 100, 100);
    hidden.minimized = true;
    ClientInfo other_monitor = make_client(9, "HDMI-A-1", 400, 500, 100, 100);
    ClientInfo ignored[3] = { c, hidden, other_monitor };
    snow_set_clients(&scene, ignored, 3, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (ground)
        TEST_CHECK(snow_pile_open_at(ground, 450.0f));
    TEST_CHECK(find_pile(&scene, 8) == NULL);
    TEST_CHECK(find_pile(&scene, 9) == NULL);
    TEST_CHECK_INT(scene.pile_count, 2);

    ClientInfo invisible = c;
    invisible.visible = false;
    snow_set_clients(&scene, &invisible, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp)
        TEST_CHECK(!cp->present);
    TEST_CHECK_INT(scene.pile_count, 2);
    ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (ground)
        TEST_CHECK(snow_pile_open_at(ground, 150.0f));

    snow_set_clients(&scene, NULL, 0, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK(find_pile(&scene, 7) == NULL);
    TEST_CHECK_INT(scene.pile_count, 1);

    ClientInfo fullscreen = c;
    fullscreen.fullscreen = true;
    snow_set_clients(&scene, &fullscreen, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK(find_pile(&scene, 7) == NULL);
    TEST_CHECK_INT(scene.pile_count, 1);
    ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (ground)
        TEST_CHECK(!snow_pile_open_at(ground, 150.0f));

    snow_set_clients(&scene, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK(find_pile(&scene, 7) != NULL);
    TEST_CHECK_INT(scene.pile_count, 2);
    snow_set_clients(&scene, &fullscreen, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp)
        TEST_CHECK(!cp->present);
    TEST_CHECK_INT(scene.pile_count, 2);

    snow_free(&scene);

    SnowScene elevated;
    snow_init(&elevated, 800, 600, 20, 6);
    ClientInfo high = make_client(7, "DP-1", 100, 100, 200, 100);
    snow_set_clients(&elevated, &high, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK_INT(elevated.pile_count, 2);
    ground = find_pile(&elevated, 0);
    TEST_CHECK(ground != NULL);
    if (ground)
        TEST_CHECK(snow_pile_open_at(ground, 150.0f));
    cp = find_pile(&elevated, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK(cp->present);
        TEST_CHECK_NEAR(cp->y, 100.0, 0.0001);
    }
    snow_free(&elevated);

    SnowScene rounded;
    snow_init(&rounded, 800, 600, 20, 8);
    ClientInfo rounded_client = make_client(7, "DP-1", 100, 500, 200, 100);
    snow_set_clients(&rounded, &rounded_client, 1, "DP-1", 0, 0, 800, 600, 10.0f, NULL);
    cp = find_pile(&rounded, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK_NEAR(cp->x, 104.0, 0.0001);
        TEST_CHECK_NEAR(cp->width, 192.0, 0.0001);
        TEST_CHECK(snow_pile_open_at(cp, 106.0f));
        TEST_CHECK(snow_pile_open_at(cp, 290.0f));
        TEST_CHECK(!snow_pile_open_at(cp, 294.0f));
    }
    snow_free(&rounded);

    SnowScene misaligned;
    snow_init(&misaligned, 800, 600, 20, 12);
    ClientInfo misaligned_client = make_client(7, "DP-1", 101, 500, 200, 100);
    snow_set_clients(&misaligned, &misaligned_client, 1, "DP-1", 0, 0, 800, 600, 0.0f,
                     NULL);
    cp = find_pile(&misaligned, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK_NEAR(cp->x, 100.0, 0.0001);
        TEST_CHECK_NEAR(cp->width, 204.0, 0.0001);
        TEST_CHECK(!snow_pile_spans_x(cp, 100.5f));
        TEST_CHECK(snow_pile_spans_x(cp, 101.0f));
        TEST_CHECK(snow_pile_spans_x(cp, 300.5f));
        TEST_CHECK(!snow_pile_spans_x(cp, 301.0f));
        TEST_CHECK(!snow_pile_open_at(cp, 100.5f));
        TEST_CHECK(snow_pile_open_at(cp, 101.0f));
        TEST_CHECK(snow_pile_open_at(cp, 298.0f));
        TEST_CHECK(!snow_pile_open_at(cp, 300.5f));
    }
    misaligned_client.x = 102;
    snow_set_clients(&misaligned, &misaligned_client, 1, "DP-1", 0, 0, 800, 600, 0.0f,
                     NULL);
    cp = find_pile(&misaligned, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK_NEAR(cp->x, 100.0, 0.0001);
        TEST_CHECK_NEAR(cp->width, 204.0, 0.0001);
        TEST_CHECK(!snow_pile_spans_x(cp, 101.5f));
        TEST_CHECK(snow_pile_spans_x(cp, 102.0f));
        TEST_CHECK(snow_pile_spans_x(cp, 301.5f));
        TEST_CHECK(!snow_pile_spans_x(cp, 302.0f));
    }
    snow_free(&misaligned);

    SnowScene barred;
    snow_init(&barred, 800, 600, 20, 9);
    BarInfo bar;
    memset(&bar, 0, sizeof(bar));
    bar.x = 200;
    bar.y = 10;
    bar.width = 200;
    bar.height = 30;
    snow_set_clients(&barred, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, &bar);
    TEST_CHECK_INT(barred.pile_count, 3);
    Pile *bp = find_pile(&barred, BAR_PILE_KEY);
    TEST_CHECK(bp != NULL);
    if (bp) {
        TEST_CHECK(bp->present);
        TEST_CHECK_NEAR(bp->x, 200.0, 0.0001);
        TEST_CHECK_NEAR(bp->y, 10.0, 0.0001);
        TEST_CHECK_NEAR(bp->width, 200.0, 0.0001);
    }
    bar.width = 8;
    snow_set_clients(&barred, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, &bar);
    TEST_CHECK(find_pile(&barred, BAR_PILE_KEY) == NULL);
    TEST_CHECK_INT(barred.pile_count, 2);
    bar.width = 200;
    bar.y = 0;
    snow_set_clients(&barred, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, &bar);
    TEST_CHECK(find_pile(&barred, BAR_PILE_KEY) == NULL);
    TEST_CHECK_INT(barred.pile_count, 2);
    snow_free(&barred);

    SnowScene nopiles;
    snow_init(&nopiles, 800, 600, 0, 10);
    snow_set_clients(&nopiles, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK_INT(nopiles.pile_count, 0);
    snow_free(&nopiles);
}

static void test_tag_switch_preserves_snow(void)
{
    Config cfg;
    config_defaults(&cfg);
    cfg.melt = 1.0f;

    SnowScene scene;
    snow_init(&scene, 800, 600, 20, 31);
    TEST_CHECK(scene.flakes != NULL);
    ClientInfo c = make_client(7, "DP-1", 100, 500, 200, 100);
    snow_set_clients(&scene, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    Pile *cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (!cp) {
        snow_free(&scene);
        return;
    }
    for (int i = 0; i < cp->count; i++)
        cp->bins[i] = 4.0f;
    Flake *landed = &scene.flakes[0];
    landed->landed = true;
    landed->pile_key = 7;
    landed->land_offset = 50.0f;
    landed->land_age = 0.5f;
    landed->x = cp->x + landed->land_offset;
    landed->y = cp->y - 4.0f;
    landed->prev_x = landed->x;
    landed->prev_y = landed->y;

    ClientInfo hidden = c;
    hidden.visible = false;
    snow_set_clients(&scene, &hidden, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK(!cp->present);
        TEST_CHECK(cp->dormant);
        for (int i = 0; i < cp->count; i++)
            TEST_CHECK_NEAR(cp->bins[i], 4.0, 0.0001);
    }
    TEST_CHECK_INT(scene.debris_count, 0);
    TEST_CHECK(landed->landed);

    float land_y = landed->y;
    for (int step = 0; step < 60; step++)
        snow_step(&scene, &cfg, (float)FIXED_DT, (double)step * FIXED_DT);
    cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK(!cp->present);
        TEST_CHECK(cp->dormant);
        for (int i = 0; i < cp->count; i++)
            TEST_CHECK_NEAR(cp->bins[i], 4.0, 0.0001);
    }
    TEST_CHECK(landed->landed);
    TEST_CHECK_NEAR(landed->y, land_y, 0.0001);
    TEST_CHECK(flakes_finite(&scene));

    snow_set_clients(&scene, &c, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK(cp->present);
        TEST_CHECK(!cp->dormant);
        for (int i = 0; i < cp->count; i++)
            TEST_CHECK_NEAR(cp->bins[i], 4.0, 0.0001);
    }
    TEST_CHECK(landed->landed);
    TEST_CHECK_NEAR(landed->land_offset, 50.0, 0.0001);

    ClientInfo minimized = c;
    minimized.minimized = true;
    snow_set_clients(&scene, &minimized, 1, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    cp = find_pile(&scene, 7);
    TEST_CHECK(cp != NULL);
    if (cp) {
        TEST_CHECK(!cp->present);
        TEST_CHECK(cp->dormant);
    }

    int debris_before = scene.debris_count;
    snow_set_clients(&scene, NULL, 0, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    TEST_CHECK(find_pile(&scene, 7) == NULL);
    TEST_CHECK_INT(scene.debris_count, debris_before);
    TEST_CHECK(!landed->landed);

    snow_free(&scene);
}

static void test_fx_system(void)
{
    Config cfg;
    config_defaults(&cfg);
    SnowScene scene;
    snow_init(&scene, 640, 320, 5, 21);
    TEST_CHECK(scene.flakes != NULL);
    snow_set_clients(&scene, NULL, 0, "DP-1", 0, 0, 640, 320, 0.0f, NULL);
    Pile *ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (!ground) {
        snow_free(&scene);
        return;
    }
    ground->reveal = 1.0f;
    float fill = ground->max_height > 0.0f ? ground->max_height * 0.25f : 2.0f;
    if (fill < 1.0f)
        fill = 1.0f;
    for (int i = 0; i < ground->count; i++) {
        if (ground->open[i])
            ground->bins[i] = fill;
    }

    TEST_CHECK(scene.fx_count == 0);
    cfg.life.enabled = false;
    snow_fx_land_puff(&scene, &cfg, 100.0f, 300.0f, 3.0f, false);
    TEST_CHECK_INT(scene.fx_count, 0);

    cfg.life.enabled = true;
    snow_fx_land_puff(&scene, &cfg, 100.0f, 300.0f, 3.0f, false);
    TEST_CHECK(scene.fx_count > 0);
    TEST_CHECK_INT(scene.fx[0].kind, FX_PUFF);

    cfg.sparkles.density = 1.0f;
    cfg.drifts.wind_threshold = 1.0f;
    cfg.drifts.intensity = 1.0f;
    cfg.life.trail_intensity = 1.0f;
    snow_set_cursor(&scene, true, 320.0f, 300.0f, 400.0f, 0.0f);
    snow_fx_step(&scene, &cfg, 0.5f, 0.0, 20.0f);
    snow_fx_land_puff(&scene, &cfg, 100.0f, 300.0f, 4.0f, true);

    int sparkles = 0;
    int puffs = 0;
    int dust = 0;
    int streams = 0;
    for (int i = 0; i < scene.fx_count; i++) {
        const FxParticle *p = &scene.fx[i];
        TEST_CHECK(p->active);
        TEST_CHECK(isfinite(p->x) && isfinite(p->y));
        TEST_CHECK(p->age >= 0.0f && p->life > 0.0f);
        if (p->kind == FX_SPARKLE)
            sparkles++;
        else if (p->kind == FX_PUFF)
            puffs++;
        else if (p->kind == FX_DUST)
            dust++;
        else if (p->kind == FX_STREAM)
            streams++;
    }
    TEST_CHECK(sparkles > 0 && sparkles <= MAX_GLINTS);
    TEST_CHECK(puffs > 0 && puffs <= MAX_PUFFS);
    TEST_CHECK(dust > 0 && dust <= MAX_DUST);
    TEST_CHECK(streams > 0 && streams <= MAX_STREAMS);
    TEST_CHECK(scene.fx_count <= MAX_FX);

    for (int step = 0; step < 30; step++)
        snow_fx_step(&scene, &cfg, (float)FIXED_DT, (double)step * FIXED_DT, 20.0f);
    TEST_CHECK(scene.fx_count <= MAX_FX);
    for (int i = 0; i < scene.fx_count; i++) {
        const FxParticle *p = &scene.fx[i];
        TEST_CHECK(p->active);
        TEST_CHECK(isfinite(p->x) && isfinite(p->y));
    }

    cfg.sparkles.enabled = false;
    cfg.life.enabled = false;
    cfg.drifts.enabled = false;
    snow_fx_step(&scene, &cfg, 0.01f, 1.0, 20.0f);
    TEST_CHECK_INT(scene.fx_count, 0);

    snow_free(&scene);
}

static void test_cursor_and_pointer(void)
{
    Config cfg;
    config_defaults(&cfg);

    SnowScene scene;
    snow_init(&scene, 800, 600, 5, 11);
    TEST_CHECK(scene.flakes != NULL);
    snow_set_clients(&scene, NULL, 0, "DP-1", 0, 0, 800, 600, 0.0f, NULL);
    for (int i = 0; i < scene.count; i++) {
        scene.flakes[i].y = 0.0f;
        scene.flakes[i].prev_y = 0.0f;
        scene.flakes[i].vy = 0.0f;
        scene.flakes[i].fall = 0.0f;
    }
    Pile *ground = find_pile(&scene, 0);
    TEST_CHECK(ground != NULL);
    if (!ground) {
        snow_free(&scene);
        return;
    }

    for (int i = 0; i < ground->count; i++)
        ground->bins[i] = 5.0f;
    int center = pile_bin_at(ground, 100.0f);
    float before = 0.0f;
    for (int i = 0; i < ground->count; i++)
        before += ground->bins[i] * PILE_BIN;

    snow_set_cursor(&scene, true, 100.0f, 595.0f, 200.0f, 0.0f);
    TEST_CHECK(scene.cursor_valid);
    TEST_CHECK_NEAR(scene.cursor_x, 100.0, 0.0001);
    TEST_CHECK_NEAR(scene.cursor_y, 595.0, 0.0001);
    TEST_CHECK_NEAR(scene.cursor_vx, 200.0, 0.0001);
    TEST_CHECK_NEAR(scene.cursor_radius, 80.0, 0.0001);

    snow_set_pointer(&scene, true, true);
    TEST_CHECK(scene.pointer_meta);
    TEST_CHECK(!scene.pointer_down);
    snow_set_pointer(&scene, false, true);
    TEST_CHECK(!scene.pointer_down);
    snow_set_pointer(&scene, true, false);
    TEST_CHECK(!scene.pointer_meta);
    TEST_CHECK(scene.pointer_down);
    snow_set_pointer(&scene, false, false);
    TEST_CHECK(!scene.pointer_down);

    cfg.pile_motion.cursor_plow = false;
    snow_step(&scene, &cfg, (float)FIXED_DT, 0.0);
    float disabled_plow = 0.0f;
    for (int i = 0; i < ground->count; i++)
        disabled_plow += ground->bins[i] * PILE_BIN;
    TEST_CHECK_NEAR(disabled_plow, before, 0.001);
    cfg.pile_motion.cursor_plow = true;

    snow_step(&scene, &cfg, (float)FIXED_DT, FIXED_DT);
    float after = 0.0f;
    for (int i = 0; i < ground->count; i++)
        after += ground->bins[i] * PILE_BIN;
    after += ground->shed;
    for (int i = 0; i < scene.debris_count; i++)
        after += scene.debris[i].area;
    float left_bank = 0.0f;
    float right_bank = 0.0f;
    for (int i = center - 9; i <= center - 4; i++)
        left_bank += ground->bins[i];
    for (int i = center + 4; i <= center + 9; i++)
        right_bank += ground->bins[i];
    TEST_CHECK_NEAR(after, before, 0.001);
    TEST_CHECK(ground->bins[center] < 5.0f);
    TEST_CHECK(left_bank > 30.0f);
    TEST_CHECK(right_bank > 30.0f);
    for (int i = 0; i < ground->count; i++)
        TEST_CHECK_INT(ground->cut[i], 0);

    for (int i = 0; i < ground->count; i++)
        ground->bins[i] = ground->max_height;
    for (int i = center - 3; i <= center + 3; i++)
        ground->bins[i] = 5.0f;
    float shed_before = ground->shed;
    snow_step(&scene, &cfg, (float)FIXED_DT, 2.0 * FIXED_DT);
    TEST_CHECK(ground->shed > shed_before);
    TEST_CHECK(flakes_finite(&scene));

    snow_set_cursor(&scene, false, 0.0f, 0.0f, 0.0f, 0.0f);
    TEST_CHECK(!scene.cursor_valid);
    TEST_CHECK(!scene.cursor_moved);
    TEST_CHECK_NEAR(scene.cursor_radius, 80.0, 0.0001);

    snow_free(&scene);
}

int main(void)
{
    test_rng();
    test_wind();
    test_pile_geometry();
    test_pile_deposit();
    test_pile_update();
    test_lifecycle_and_count();
    test_depth_layers();
    test_step_determinism_and_bounds();
    test_resize();
    test_clients_and_piles();
    test_tag_switch_preserves_snow();
    test_fx_system();
    test_cursor_and_pointer();
    return test_summary("test_snow");
}
