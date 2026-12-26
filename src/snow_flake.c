#include "snow_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rng_next(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

float rng_unit(uint64_t *state)
{
    return (float)(rng_next(state) >> 40) / 16777216.0f;
}

float rng_range(uint64_t *state, float lo, float hi)
{
    return lo + (hi - lo) * rng_unit(state);
}

static float lerp_f(float a, float b, float t)
{
    return a + (b - a) * t;
}

float clamp_f(float v, float lo, float hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

void cursor_affect(bool has_cursor, float cursor_x, float cursor_y, float cursor_vx,
                          float cursor_vy, float cursor_radius, float dt, float fx, float fy,
                          float *vx, float *vy)
{
    if (!has_cursor)
        return;
    float dx = fx - cursor_x;
    float dy = fy - cursor_y;
    float distance_sq = dx * dx + dy * dy;
    if (distance_sq >= cursor_radius * cursor_radius)
        return;
    float distance = sqrtf(distance_sq);
    if (distance < 1.0f)
        distance = 1.0f;
    float near = 1.0f - distance / cursor_radius;
    near *= near;
    *vx += dx / distance * 700.0f * near * dt;
    *vy += dy / distance * 700.0f * near * dt;
    float speed = sqrtf(cursor_vx * cursor_vx + cursor_vy * cursor_vy);
    float drag = near * 10.0f * dt;
    if (drag > 1.0f)
        drag = 1.0f;
    drag *= speed / 200.0f;
    if (drag > 1.0f)
        drag = 1.0f;
    *vx += (cursor_vx * 0.6f - *vx) * drag;
    *vy += (cursor_vy * 0.6f - *vy) * drag;
}

void snow_set_cursor(SnowScene *scene, bool valid, float x, float y, float vx, float vy)
{
    if (!valid) {
        scene->cursor_valid = false;
        scene->cursor_moved = false;
        scene->cursor_x = 0.0f;
        scene->cursor_y = 0.0f;
        scene->cursor_vx = 0.0f;
        scene->cursor_vy = 0.0f;
        scene->cursor_radius = 80.0f;
        return;
    }
    if (scene->cursor_valid && (x != scene->cursor_x || y != scene->cursor_y)) {
        scene->cursor_prev_x = scene->cursor_x;
        scene->cursor_prev_y = scene->cursor_y;
        scene->cursor_moved = true;
    }
    scene->cursor_valid = true;
    scene->cursor_x = x;
    scene->cursor_y = y;
    scene->cursor_vx = vx;
    scene->cursor_vy = vy;
    scene->cursor_radius = 80.0f;
}

static float lattice(int32_t x, int32_t y, int32_t z)
{
    uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^
                 (uint32_t)z * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (float)(h & 0x00ffffffu) / 8388607.5f - 1.0f;
}

static float fade_f(float t)
{
    return t * t * (3.0f - 2.0f * t);
}

float noise3(float x, float y, float z)
{
    float xf = floorf(x);
    float yf = floorf(y);
    float zf = floorf(z);
    int32_t xi = (int32_t)xf;
    int32_t yi = (int32_t)yf;
    int32_t zi = (int32_t)zf;
    int32_t xj = xi + 1;
    int32_t yj = yi + 1;
    float u = fade_f(x - xf);
    float v = fade_f(y - yf);
    float w = fade_f(z - zf);

    float a0 = lerp_f(lattice(xi, yi, zi), lattice(xj, yi, zi), u);
    float b0 = lerp_f(lattice(xi, yj, zi), lattice(xj, yj, zi), u);
    float p0 = lerp_f(a0, b0, v);
    float a1 = lerp_f(lattice(xi, yi, zi + 1), lattice(xj, yi, zi + 1), u);
    float b1 = lerp_f(lattice(xi, yj, zi + 1), lattice(xj, yj, zi + 1), u);
    float p1 = lerp_f(a1, b1, v);
    return lerp_f(p0, p1, w);
}

static SpriteShape pick_crystal(uint64_t *rng)
{
    int index = (int)(rng_unit(rng) * 3.0f);
    if (index < 0)
        index = 0;
    else if (index > 2)
        index = 2;
    return (SpriteShape)((int)SHAPE_CRYSTAL0 + index);
}

void spawn_flake(Flake *f, SnowScene *scene, bool initial, int forced_layer)
{
    uint64_t *rng = &scene->rng;
    int layers = scene->depth_layers;
    if (layers < 1 || layers > 3)
        layers = 3;
    int layer;
    if (forced_layer >= 0) {
        layer = forced_layer;
        if (layer > 2)
            layer = 2;
    } else if (layers == 1) {
        layer = 1;
    } else if (layers == 2) {
        layer = rng_unit(rng) < 0.55f ? 0 : 2;
    } else {
        float pick = rng_unit(rng);
        layer = pick < 0.42f ? 0 : (pick < 0.80f ? 1 : 2);
    }

    float radius;
    float alpha;
    float fall;
    float depth;
    SpriteShape shape;
    bool bokeh = scene->season == SEASON_SNOW && layer == 2 && rng_unit(rng) < 0.10f;

    if (bokeh) {
        radius = 5.0f * rng_range(rng, 1.8f, 3.2f);
        alpha = rng_range(rng, 0.13f, 0.25f);
        fall = 98.0f * rng_range(rng, 1.10f, 1.45f);
        depth = 1.0f;
        shape = SHAPE_BOKEH;
        layer = 2;
    } else if (layer == 0) {
        /* Far layer: small, faint, slow, soft. */
        radius = rng_range(rng, 2.0f, 2.9f);
        alpha = rng_range(rng, 0.38f, 0.55f);
        fall = rng_range(rng, 26.0f, 42.0f);
        depth = 0.15f;
        shape = SHAPE_SOFT;
    } else if (layer == 1) {
        /* Middle layer: crisp dots, occasional small crystal. */
        radius = rng_range(rng, 3.0f, 4.0f);
        alpha = rng_range(rng, 0.62f, 0.82f);
        fall = rng_range(rng, 46.0f, 68.0f);
        depth = 0.50f;
        shape = SHAPE_DOT;
        if (radius >= 3.45f && rng_unit(rng) < 0.35f)
            shape = pick_crystal(rng);
    } else {
        /* Near layer: large, bright, fast; crystals are a minority. */
        radius = rng_range(rng, 3.7f, 5.0f);
        alpha = rng_range(rng, 0.84f, 1.0f);
        fall = rng_range(rng, 70.0f, 98.0f);
        depth = 0.90f;
        shape = SHAPE_DOT;
        if (radius >= 3.8f && rng_unit(rng) < 0.60f)
            shape = pick_crystal(rng);
    }

    /* Seasons trade the snow look for leaves or petals: slower fall, wider
     * sway, faster tumble. The [season] multipliers stack on top. */
    float season_fall = 1.0f;
    float season_sway = 1.0f;
    float season_spin = 1.0f;
    if (scene->season == SEASON_LEAVES) {
        shape = SHAPE_LEAF;
        season_fall = 0.55f;
        season_sway = 1.9f;
        season_spin = 1.6f;
    } else if (scene->season == SEASON_PETALS) {
        shape = SHAPE_PETAL;
        season_fall = 0.70f;
        season_sway = 1.5f;
        season_spin = 1.25f;
    }
    season_fall *= scene->season_tune.fall > 0.0f ? scene->season_tune.fall : 1.0f;
    season_sway *= scene->season_tune.sway > 0.0f ? scene->season_tune.sway : 1.0f;
    season_spin *= scene->season_tune.spin > 0.0f ? scene->season_tune.spin : 1.0f;
    fall *= season_fall;

    float dt = (float)FIXED_DT;
    float tau_x = lerp_f(1.4f, 0.55f, depth);
    float tau_y = lerp_f(1.0f, 0.55f, depth);

    f->x = rng_range(rng, -MARGIN, (float)scene->width + MARGIN);
    f->y = initial ? rng_range(rng, 0.0f, (float)scene->height)
                   : -rng_range(rng, 6.0f, TOP_SPAWN);
    f->prev_x = f->x;
    f->prev_y = f->y;
    f->vx = 0.0f;
    f->vy = fall;
    f->radius = radius;
    f->alpha = alpha;
    f->fall = fall;
    f->depth = depth;
    f->sway = rng_range(rng, 6.0f, 20.0f) * lerp_f(0.6f, 1.1f, depth) * season_sway;
    f->sway_rate = rng_range(rng, 0.7f, 1.9f) * lerp_f(1.3f, 0.8f, depth);
    f->phase = rng_range(rng, 0.0f, TAU);
    f->spin_rate = (rng_unit(rng) < 0.5f ? -1.0f : 1.0f) * rng_range(rng, 0.35f, 1.8f) *
                   season_spin;
    f->spin_phase = rng_range(rng, 0.0f, TAU);
    f->color = rng_unit(rng) < 0.25f ? 1u : 0u;
    f->drag_x = 1.0f - expf(-dt / tau_x);
    f->drag_y = 1.0f - expf(-dt / tau_y);
    f->life = 0.0f;
    f->land_offset = 0.0f;
    f->land_age = 0.0f;
    f->pile_key = 0;
    f->shape = shape;
    f->layer = (uint8_t)layer;
    f->landed = false;
    f->debris = false;
    f->area = 0.0f;
}


bool spawn_clump_area(SnowScene *scene, float x, float y, float vx, float vy,
                             float area)
{
    if (scene->debris_count >= MAX_DEBRIS)
        return false;
    Flake *f = &scene->debris[scene->debris_count++];
    memset(f, 0, sizeof(*f));
    float dt = (float)FIXED_DT;
    f->x = x;
    f->y = y;
    f->prev_x = x;
    f->prev_y = y;
    f->vx = vx;
    f->vy = vy;
    f->area = area > 0.5f ? area : PILE_CLUMP_AREA * 0.45f;
    f->radius = clamp_f(sqrtf(f->area * 0.42f), 1.1f, 7.0f);
    f->alpha = rng_range(&scene->rng, 0.72f, 0.95f);
    f->fall = 0.0f;
    f->depth = 1.0f;
    f->shape = scene->season == SEASON_LEAVES   ? SHAPE_LEAF
               : scene->season == SEASON_PETALS ? SHAPE_PETAL
                                                : SHAPE_DOT;
    f->life = 8.0f;
    f->drag_x = 1.0f - expf(-dt / 0.55f);
    f->drag_y = 1.0f - expf(-dt / 0.55f);
    f->layer = 2;
    f->debris = true;
    return true;
}

void spawn_clump(SnowScene *scene, float x, float y, float vx, float vy)
{
    (void)spawn_clump_area(scene, x, y, vx, vy, PILE_CLUMP_AREA * 0.45f);
}

void release_landed(SnowScene *scene, int key)
{
    for (int i = 0; i < scene->count; i++) {
        Flake *f = &scene->flakes[i];
        if (f->landed && f->pile_key == key) {
            f->landed = false;
            f->vx = 0.0f;
            f->vy = 0.0f;
        }
    }
}
