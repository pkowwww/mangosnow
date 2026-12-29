#include "snow_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Scene lifecycle ---------- */

void snow_init(SnowScene *scene, int width, int height, int count, uint64_t seed)
{
    memset(scene, 0, sizeof(*scene));
    scene->width = width;
    scene->height = height;
    scene->count = count;
    scene->depth_layers = 3;
    scene->rng = seed ? seed : 0x9e3779b97f4a7c15ULL;
    if (count <= 0)
        return;

    scene->flakes = calloc((size_t)count, sizeof(Flake));
    Flake *raw = calloc((size_t)count, sizeof(Flake));
    if (!scene->flakes || !raw) {
        free(scene->flakes);
        free(raw);
        scene->flakes = NULL;
        scene->count = 0;
        return;
    }

    int layer_counts[3] = {0, 0, 0};
    for (int i = 0; i < count; i++) {
        spawn_flake(&raw[i], scene, true, -1);
        layer_counts[raw[i].layer]++;
    }

    int offsets[3] = {
        0,
        layer_counts[0],
        layer_counts[0] + layer_counts[1],
    };
    for (int i = 0; i < count; i++) {
        int layer = raw[i].layer;
        scene->flakes[offsets[layer]++] = raw[i];
    }
    free(raw);
}

void snow_free(SnowScene *scene)
{
    for (int i = 0; i < scene->pile_count; i++)
        pile_free(&scene->piles[i]);
    scene->pile_count = 0;
    scene->debris_count = 0;
    memset(scene->balls, 0, sizeof(scene->balls));
    scene->ball_count = 0;
    scene->balls_started = false;
    free(scene->flakes);
    scene->flakes = NULL;
    scene->count = 0;
}

void snow_resize(SnowScene *scene, int width, int height)
{
    if (width <= 0 || height <= 0)
        return;
    scene->width = width;
    scene->height = height;
    float span = (float)width + MARGIN * 2.0f;
    for (int i = 0; i < scene->count; i++) {
        Flake *f = &scene->flakes[i];
        while (f->x < -MARGIN) {
            f->x += span;
            f->prev_x += span;
        }
        while (f->x > (float)width + MARGIN) {
            f->x -= span;
            f->prev_x -= span;
        }
        if (f->y > (float)height + MARGIN) {
            f->y = -rng_range(&scene->rng, 6.0f, TOP_SPAWN);
            f->prev_y = f->y;
        }
    }
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        float max_x = (float)width - b->r;
        if (max_x < b->r)
            max_x = b->r;
        if (b->x > max_x)
            b->x = max_x;
        if (b->x < b->r)
            b->x = b->r;
        b->prev_x = b->x;
        b->y = ball_ground_surface(scene, b->x) - b->r;
        b->prev_y = b->y;
    }
}

static int flake_layer_cmp(const void *a, const void *b)
{
    const Flake *fa = a;
    const Flake *fb = b;
    return (int)fa->layer - (int)fb->layer;
}

/* Grows or shrinks the flake array without touching piles or snowballs, so a
 * SIGHUP config reload can change the count live. Shrinking only moves the
 * end of the used range (the allocation is kept for a later regrow). */
void snow_set_count(SnowScene *scene, int count)
{
    if (count < 0)
        count = 0;
    if (count == scene->count)
        return;
    if (count < scene->count) {
        scene->count = count;
        return;
    }
    if (scene->width <= 0 || scene->height <= 0)
        return;

    Flake *next = realloc(scene->flakes, (size_t)count * sizeof(Flake));
    if (!next)
        return;
    scene->flakes = next;
    for (int i = scene->count; i < count; i++)
        spawn_flake(&scene->flakes[i], scene, true, -1);
    scene->count = count;
    /* Keep far flakes before near ones, like snow_init() does, so newly
     * added flakes do not change the draw order of existing layers. */
    qsort(scene->flakes, (size_t)count, sizeof(Flake), flake_layer_cmp);
}

/* Reassigns all flakes when the configured number of parallax layers changes,
 * so a live config reload takes effect immediately. */
void snow_set_depth_layers(SnowScene *scene, int layers)
{
    if (layers < 1)
        layers = 1;
    else if (layers > 3)
        layers = 3;
    if (layers == scene->depth_layers)
        return;
    scene->depth_layers = layers;
    if (scene->count <= 0 || !scene->flakes || scene->width <= 0 || scene->height <= 0)
        return;
    for (int i = 0; i < scene->count; i++)
        spawn_flake(&scene->flakes[i], scene, true, -1);
    qsort(scene->flakes, (size_t)scene->count, sizeof(Flake), flake_layer_cmp);
}

/* Slow, smoothly varying wind built from two octaves of Perlin noise. The
 * amplitudes add up to 1, so gusts stay inside wind +/- wind_gust. */
float snow_wind_at(const Config *cfg, float time)
{
    float gust = 0.75f * noise3(time * 0.21f, 11.7f, 3.3f) +
                 0.25f * noise3(time * 0.63f, 5.1f, 8.2f);
    return cfg->wind + cfg->wind_gust * gust;
}

static float cursor_pile_deposit(Pile *pile, float x, float area)
{
    int center = pile_bin_at(pile, x);
    if (center < 0 || area <= 0.0f)
        return 0.0f;
    int first = center - 3;
    int last = center + 3;
    if (first < 0)
        first = 0;
    if (last >= pile->count)
        last = pile->count - 1;
    float before = 0.0f;
    for (int i = first; i <= last; i++)
        before += pile->bins[i];
    pile_deposit(pile, x, area);
    float after = 0.0f;
    for (int i = first; i <= last; i++)
        after += pile->bins[i];
    return (after - before) * PILE_BIN;
}

void snow_step(SnowScene *scene, const Config *cfg, float dt, double time)
{
    float t = (float)time;
    float wind = snow_wind_at(cfg, t);
    float span = (float)scene->width + MARGIN * 2.0f;
    float bottom = (float)scene->height + MARGIN;
    float radius = scene->cursor_radius > 0.0f ? scene->cursor_radius : 80.0f;
    bool has_cursor = scene->cursor_valid &&
                      scene->cursor_x > -radius && scene->cursor_x < (float)scene->width + radius &&
                      scene->cursor_y > -radius && scene->cursor_y < (float)scene->height + radius;
    float cursor_x = scene->cursor_x;
    float cursor_y = scene->cursor_y;
    float cursor_vx = scene->cursor_vx;
    float cursor_vy = scene->cursor_vy;

    for (int i = 0; i < scene->count; i++) {
        Flake *f = &scene->flakes[i];
        f->prev_x = f->x;
        f->prev_y = f->y;
        if (f->landed) {
            Pile *pile = find_pile(scene, f->pile_key);
            if (!pile || (!pile->present && !pile->dormant) ||
                !snow_pile_open_at(pile, pile->x + f->land_offset)) {
                f->landed = false;
                f->vx = 0.0f;
                f->vy = 0.0f;
                continue;
            }
            if (pile->dormant)
                continue;
            f->x = pile->x + f->land_offset;
            f->y = pile->y - snow_pile_height_at(pile, f->x) - f->radius * 0.35f;
            f->land_age += dt / PILE_SETTLE_TIME;
            if (f->land_age >= 1.0f)
                spawn_flake(f, scene, false, f->layer);
            continue;
        }

        float sway_v = f->sway * f->sway_rate * cosf(t * f->sway_rate + f->phase);
        float target_vx = wind * (0.75f + 0.25f * f->depth) + sway_v;
        if (cfg->life.enabled && cfg->life.wobble && cfg->life.wobble_intensity > 0.0f) {
            float wob = cfg->life.wobble_intensity;
            float flutter = sinf(t * f->sway_rate * 2.3f + f->phase * 1.7f) +
                            0.45f * sinf(t * f->sway_rate * 4.1f + f->phase * 2.9f);
            target_vx += flutter * 13.0f * wob * (0.5f + f->depth);
        }
        f->vx += (target_vx - f->vx) * f->drag_x;
        f->vy += (f->fall - f->vy) * f->drag_y;
        cursor_affect(has_cursor, cursor_x, cursor_y, cursor_vx, cursor_vy, radius, dt,
                      f->x, f->y, &f->vx, &f->vy);
        float foot_before = f->y + f->radius * 0.5f;
        f->x += f->vx * dt;
        f->y += f->vy * dt;

        if (f->x < -MARGIN) {
            f->x += span;
            f->prev_x += span;
        } else if (f->x > (float)scene->width + MARGIN) {
            f->x -= span;
            f->prev_x -= span;
        }

        float foot = f->y + f->radius * 0.5f;
        if (f->shape != SHAPE_BOKEH && f->vy > 0.0f &&
            try_land(scene, cfg, f, foot_before, foot))
            continue;

        if (f->y > bottom)
            spawn_flake(f, scene, false, f->layer);
    }

    for (int i = 0; i < scene->debris_count;) {
        Flake *f = &scene->debris[i];
        f->prev_x = f->x;
        f->prev_y = f->y;
        float target_vx = wind * 0.25f;
        f->vx += (target_vx - f->vx) * f->drag_x;
        f->vy += 1150.0f * dt;
        if (f->vy > 1000.0f)
            f->vy = 1000.0f;
        float foot_before = f->y + f->radius * 0.5f;
        f->x += f->vx * dt;
        f->y += f->vy * dt;
        float foot = f->y + f->radius * 0.5f;
        bool landed = f->vy > 0.0f && debris_try_land(scene, cfg, f, foot_before, foot);
        if (landed || f->y > (float)scene->height + 10.0f) {
            if (!landed) {
                Pile *ground = find_pile(scene, 0);
                if (ground && ground->present && snow_pile_open_at(ground, f->x)) {
                    float area = f->area > 0.5f ? f->area : 0.0f;
                    if (area > 0.0f)
                        pile_deposit(ground, f->x, area);
                }
            }
            scene->debris[i] = scene->debris[scene->debris_count - 1];
            scene->debris_count--;
            continue;
        }
        i++;
    }

    /* A moving cursor plows snow into side banks, with overflow shedding. */
    if (has_cursor && cfg->pile_motion.cursor_plow) {
        float cursor_speed = sqrtf(cursor_vx * cursor_vx + cursor_vy * cursor_vy);
        if (cursor_speed >= 80.0f) {
            float reach = 14.0f;
            for (int pi = 0; pi < scene->pile_count; pi++) {
                Pile *pile = &scene->piles[pi];
                if (!pile->present)
                    continue;
                float surface = pile->y - snow_pile_height_at(pile, cursor_x);
                if (cursor_x < pile->x - reach || cursor_x > pile->x + pile->width + reach ||
                    cursor_y < surface - 10.0f || cursor_y > pile->y + 8.0f)
                    continue;
                float moved = 0.0f;
                for (int i = 0; i < pile->count; i++) {
                    if (!pile->open[i] || pile->bins[i] <= 0.0f)
                        continue;
                    float center = pile->x + ((float)i + 0.5f) * PILE_BIN;
                    float near = 1.0f - fabsf(center - cursor_x) / reach;
                    if (near <= 0.0f)
                        continue;
                    float amount = dt * 40.0f * near;
                    if (amount > 1.0f)
                        amount = 1.0f;
                    float taken = pile->bins[i] * amount;
                    pile->bins[i] -= taken;
                    moved += taken * PILE_BIN;
                }
                float bank_offset = reach + 3.0f * PILE_BIN;
                float deposited = cursor_pile_deposit(pile, cursor_x - bank_offset,
                                                       moved * 0.5f) +
                                  cursor_pile_deposit(pile, cursor_x + bank_offset,
                                                       moved * 0.5f);
                if (moved > deposited)
                    pile->shed += moved - deposited;
                while (pile->shed >= PILE_CLUMP_AREA) {
                    pile->shed -= PILE_CLUMP_AREA;
                    float x = cursor_x + rng_range(&scene->rng, -reach, reach);
                    float y = surface - rng_range(&scene->rng, 0.0f, 4.0f);
                    float vx = cursor_vx * 0.3f + rng_range(&scene->rng, -50.0f, 50.0f);
                    float vy = cursor_vy * 0.15f - rng_range(&scene->rng, 30.0f, 110.0f);
                    spawn_clump(scene, x, y, vx, vy);
                }
            }
        }
    }

    snow_step_balls(scene, cfg, dt);

    scene->pile_accum += dt;
    if (scene->pile_accum >= PILE_UPDATE_DT - 1e-5f) {
        float pdt = scene->pile_accum;
        scene->pile_accum = 0.0f;
        float area = (float)scene->width * (float)scene->height / (1920.0f * 1080.0f);
        if (area < 0.1f)
            area = 0.1f;
        float growth = PILE_GROWTH * ((float)scene->count / 150.0f) / area;
        float melt_time = cfg->melt > 0.01f ? cfg->melt : 300.0f;
        for (int i = 0; i < scene->pile_count; i++) {
            Pile *pile = &scene->piles[i];
            if (pile->dormant)
                continue;
            pile->reveal += pdt / 0.5f;
            if (pile->reveal > 1.0f)
                pile->reveal = 1.0f;
            float g = (pile->present && pile->max_height > 0.0f) ? growth : 0.0f;
            pile_update(scene, pile, pdt, time, g, melt_time);
        }
    }

    snow_fx_step(scene, cfg, dt, time, wind);
}
