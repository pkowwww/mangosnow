#include "mangosnow.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MARGIN 80.0f
#define TOP_SPAWN 60.0f
#define TAU 6.28318530717958647692f

#define PILE_BIN 4.0f
#define PILE_REPOSE 0.7f
#define PILE_GROWTH 0.1f
#define PILE_LEDGE_CHANCE 0.12f
#define PILE_BAR_CHANCE 0.35f
#define PILE_GROUND_CHANCE 0.6f
#define PILE_CLUMP_AREA 16.0f
#define PILE_SETTLE_TIME 1.8f
#define PILE_HEIGHT 12.0f
#define PILE_UPDATE_DT (1.0f / 30.0f)
#define PILE_SEGMENTS_MAX 64

#define BALL_R_START_MIN 9.0f
#define BALL_R_START_MAX 11.0f
#define BALL_R_MAX 26.0f
#define BALL_GROWTH_FACTOR 2.0f
#define BALL_FRICTION_TAU 0.75f
#define BALL_STACK_FRICTION_TAU 0.4f
#define BALL_MAX_SPEED 900.0f
#define BALL_GRAVITY 1450.0f
#define BALL_MAX_FALL 1600.0f
#define BALL_GRAB_MARGIN 8.0f
#define BALL_COLLIDE_SPEED 8.0f
#define BALL_SPAWN_INTERVAL 4.0f
#define BALL_FREE_TARGET 3

static uint64_t rng_next(uint64_t *state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}

static float rng_unit(uint64_t *state)
{
    return (float)(rng_next(state) >> 40) / 16777216.0f;
}

static float rng_range(uint64_t *state, float lo, float hi)
{
    return lo + (hi - lo) * rng_unit(state);
}

static float lerp_f(float a, float b, float t)
{
    return a + (b - a) * t;
}

static float clamp_f(float v, float lo, float hi)
{
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

static void cursor_affect(bool has_cursor, float cursor_x, float cursor_y, float cursor_vx,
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

static float noise3(float x, float y, float z)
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

static void spawn_flake(Flake *f, SnowScene *scene, bool initial, int forced_layer)
{
    uint64_t *rng = &scene->rng;
    int layer;
    if (forced_layer >= 0) {
        layer = forced_layer;
        if (layer > 2)
            layer = 2;
    } else {
        float pick = rng_unit(rng);
        layer = pick < 0.42f ? 0 : (pick < 0.80f ? 1 : 2);
    }

    float radius;
    float alpha;
    float fall;
    float depth;
    SpriteShape shape;
    bool bokeh = layer == 2 && rng_unit(rng) < 0.10f;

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
    f->sway = rng_range(rng, 6.0f, 20.0f) * lerp_f(0.6f, 1.1f, depth);
    f->sway_rate = rng_range(rng, 0.7f, 1.9f) * lerp_f(1.3f, 0.8f, depth);
    f->phase = rng_range(rng, 0.0f, TAU);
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
}

/* ---------- Piles ---------- */

static Pile *find_pile(SnowScene *scene, int key)
{
    for (int i = 0; i < scene->pile_count; i++) {
        if (scene->piles[i].key == key)
            return &scene->piles[i];
    }
    return NULL;
}

static int pile_bin_at(const Pile *pile, float x)
{
    float pos = (x - pile->x) / PILE_BIN;
    if (pos < 0.0f)
        return -1;
    int i = (int)pos;
    if (i >= pile->count)
        return -1;
    return i;
}

bool snow_pile_open_at(const Pile *pile, float x)
{
    int i = pile_bin_at(pile, x);
    return i >= 0 && pile->open[i] != 0;
}

float snow_pile_height_at(const Pile *pile, float x)
{
    if (pile->count <= 0)
        return 0.0f;
    float pos = (x - pile->x) / PILE_BIN - 0.5f;
    float fl = floorf(pos);
    int i = (int)fl;
    float t = pos - fl;
    int last = pile->count - 1;
    bool walled = pile->key == 0;
    float h0;
    float h1;
    if (walled) {
        int a = i < 0 ? 0 : (i > last ? last : i);
        int b = i + 1 < 0 ? 0 : (i + 1 > last ? last : i + 1);
        h0 = pile->bins[a];
        h1 = pile->bins[b];
    } else {
        h0 = (i < 0 || i > last) ? 0.0f : pile->bins[i];
        int j = i + 1;
        h1 = (j < 0 || j > last) ? 0.0f : pile->bins[j];
    }
    return h0 + (h1 - h0) * t;
}

static bool pile_alloc(Pile *pile, int count)
{
    pile->bins = calloc((size_t)count, sizeof(float));
    pile->open = malloc((size_t)count);
    pile->shown_bins = calloc((size_t)count, sizeof(float));
    if (!pile->bins || !pile->open || !pile->shown_bins) {
        free(pile->bins);
        free(pile->open);
        free(pile->shown_bins);
        pile->bins = NULL;
        pile->open = NULL;
        pile->shown_bins = NULL;
        return false;
    }
    memset(pile->open, 1, (size_t)count);
    pile->count = count;
    pile->shed = 0.0f;
    pile->reveal = 0.0f;
    pile->shown_reveal = 0.0f;
    return true;
}

static void pile_free(Pile *pile)
{
    free(pile->bins);
    free(pile->open);
    free(pile->shown_bins);
    memset(pile, 0, sizeof(*pile));
}

static bool pile_resize(Pile *pile, int count)
{
    if (count == pile->count)
        return true;
    float *bins = calloc((size_t)count, sizeof(float));
    uint8_t *open = malloc((size_t)count);
    float *shown = calloc((size_t)count, sizeof(float));
    if (!bins || !open || !shown) {
        free(bins);
        free(open);
        free(shown);
        return false;
    }
    memset(open, 1, (size_t)count);
    int keep = pile->count < count ? pile->count : count;
    if (keep > 0) {
        memcpy(bins, pile->bins, (size_t)keep * sizeof(float));
        memcpy(open, pile->open, (size_t)keep);
        memcpy(shown, pile->shown_bins, (size_t)keep * sizeof(float));
    }
    free(pile->bins);
    free(pile->open);
    free(pile->shown_bins);
    pile->bins = bins;
    pile->open = open;
    pile->shown_bins = shown;
    pile->count = count;
    return true;
}

static void snow_add_damage(SnowScene *scene, float x0, float y0, float x1, float y1)
{
    if (x1 <= x0 || y1 <= y0)
        return;
    Rect r;
    r.x0 = (int)floorf(x0) - 1;
    r.y0 = (int)floorf(y0) - 1;
    r.x1 = (int)ceilf(x1) + 1;
    r.y1 = (int)ceilf(y1) + 1;
    for (int i = 0; i < scene->pile_damage_count; i++) {
        Rect *e = &scene->pile_damage[i];
        if (r.x0 <= e->x1 + 2 && e->x0 <= r.x1 + 2 && r.y0 <= e->y1 + 2 &&
            e->y0 <= r.y1 + 2) {
            if (r.x0 < e->x0)
                e->x0 = r.x0;
            if (r.y0 < e->y0)
                e->y0 = r.y0;
            if (r.x1 > e->x1)
                e->x1 = r.x1;
            if (r.y1 > e->y1)
                e->y1 = r.y1;
            return;
        }
    }
    if (scene->pile_damage_count >= PILE_DAMAGE_MAX) {
        scene->pile_damage_overflow = true;
        return;
    }
    scene->pile_damage[scene->pile_damage_count++] = r;
}

static void pile_add_damage(SnowScene *scene, const Pile *pile)
{
    snow_add_damage(scene, pile->x - 2.0f, pile->y - pile->max_height - 4.0f,
                    pile->x + pile->width + 2.0f, pile->y + 3.0f);
}

static void spawn_clump(SnowScene *scene, float x, float y, float vx, float vy)
{
    if (scene->debris_count >= MAX_DEBRIS)
        return;
    Flake *f = &scene->debris[scene->debris_count++];
    memset(f, 0, sizeof(*f));
    float dt = (float)FIXED_DT;
    f->x = x;
    f->y = y;
    f->prev_x = x;
    f->prev_y = y;
    f->vx = vx;
    f->vy = vy;
    f->radius = rng_range(&scene->rng, 1.2f, 2.6f);
    f->alpha = rng_range(&scene->rng, 0.7f, 0.95f);
    f->fall = rng_range(&scene->rng, 170.0f, 260.0f);
    f->depth = 1.0f;
    f->shape = SHAPE_DOT;
    f->life = rng_range(&scene->rng, 2.0f, 3.2f);
    f->drag_x = 1.0f - expf(-dt / 0.55f);
    f->drag_y = 1.0f - expf(-dt / 0.55f);
    f->layer = 2;
    f->debris = true;
}

static void release_landed(SnowScene *scene, int key)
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

static void avalanche(SnowScene *scene, Pile *pile, float dx, float dy)
{
    float throw_x = clamp_f(dx * 3.0f, -160.0f, 160.0f);
    float throw_y = clamp_f(dy * 2.0f, -120.0f, 60.0f);
    float carried = 0.0f;
    for (int i = 0; i < pile->count; i++) {
        float height = pile->bins[i];
        carried += height * PILE_BIN;
        float top = pile->y - height;
        pile->bins[i] = 0.0f;
        while (carried >= PILE_CLUMP_AREA && scene->debris_count < MAX_DEBRIS) {
            carried -= PILE_CLUMP_AREA;
            float x = pile->x + ((float)i + rng_unit(&scene->rng)) * PILE_BIN;
            float y = rng_range(&scene->rng, top, pile->y);
            float vx = throw_x + rng_range(&scene->rng, -35.0f, 35.0f);
            float vy = throw_y + rng_range(&scene->rng, -40.0f, 30.0f);
            spawn_clump(scene, x, y, vx, vy);
        }
    }
}

static bool pile_update_open(Pile *pile, const float *seg_s, const float *seg_e, int seg_count)
{
    bool changed = false;
    for (int i = 0; i < pile->count; i++) {
        float center = pile->x + ((float)i + 0.5f) * PILE_BIN;
        bool open = false;
        for (int s = 0; s < seg_count; s++) {
            if (center >= seg_s[s] && center < seg_e[s]) {
                open = true;
                break;
            }
        }
        uint8_t value = open ? 1u : 0u;
        if (pile->open[i] != value) {
            pile->open[i] = value;
            changed = true;
        }
    }
    return changed;
}

static void place_pile(SnowScene *scene, int key, float x, float y, float width,
                       float max_height, const float *seg_s, const float *seg_e, int seg_count)
{
    Pile *pile = find_pile(scene, key);
    if (!pile) {
        if (scene->pile_count >= MAX_PILES)
            return;
        pile = &scene->piles[scene->pile_count];
        memset(pile, 0, sizeof(*pile));
        pile->key = key;
        pile->x = x;
        pile->y = y;
        pile->width = width;
        pile->max_height = max_height;
        int count = (int)ceilf(width / PILE_BIN);
        if (count < 1)
            count = 1;
        if (!pile_alloc(pile, count))
            return;
        pile_update_open(pile, seg_s, seg_e, seg_count);
        pile->present = true;
        pile->reveal = 0.0f;
        pile->shown_reveal = 0.0f;
        scene->pile_count++;
        pile_add_damage(scene, pile);
        return;
    }

    float dx = x - pile->x;
    float dy = y - pile->y;
    bool moved = fabsf(dx) > 0.001f || fabsf(dy) > 0.001f;
    bool big_move = fabsf(dx) > 1.5f || fabsf(dy) > 1.5f;
    bool resized = fabsf(pile->width - width) > 0.5f;
    bool height_changed = fabsf(pile->max_height - max_height) > 0.01f;
    bool was_present = pile->present;

    if (!moved && !resized && !height_changed && was_present) {
        if (pile_update_open(pile, seg_s, seg_e, seg_count))
            pile_add_damage(scene, pile);
        return;
    }

    if (was_present)
        pile_add_damage(scene, pile);

    if (big_move) {
        if (was_present)
            avalanche(scene, pile, dx, dy);
        memset(pile->bins, 0, (size_t)pile->count * sizeof(float));
        release_landed(scene, key);
    }

    pile->x = x;
    pile->y = y;
    if (resized) {
        int count = (int)ceilf(width / PILE_BIN);
        if (count < 1)
            count = 1;
        if (pile_resize(pile, count))
            pile->width = width;
    }
    pile->max_height = max_height;
    pile_update_open(pile, seg_s, seg_e, seg_count);
    if (!pile->present) {
        pile->present = true;
        pile->reveal = 0.0f;
        pile->shown_reveal = 0.0f;
    }
    pile_add_damage(scene, pile);
}

static int cut_segments(float *seg_s, float *seg_e, int count, float cut_s, float cut_e)
{
    float ns[PILE_SEGMENTS_MAX];
    float ne[PILE_SEGMENTS_MAX];
    int out = 0;
    for (int i = 0; i < count; i++) {
        float s = seg_s[i];
        float e = seg_e[i];
        if (e <= cut_s || s >= cut_e) {
            if (out < PILE_SEGMENTS_MAX) {
                ns[out] = s;
                ne[out] = e;
                out++;
            }
            continue;
        }
        if (s < cut_s && out < PILE_SEGMENTS_MAX) {
            ns[out] = s;
            ne[out] = cut_s;
            out++;
        }
        if (e > cut_e && out < PILE_SEGMENTS_MAX) {
            ns[out] = cut_e;
            ne[out] = e;
            out++;
        }
    }
    for (int i = 0; i < out; i++) {
        seg_s[i] = ns[i];
        seg_e[i] = ne[i];
    }
    return out;
}

void snow_set_clients(SnowScene *scene, const ClientInfo *clients, int count,
                      const char *monitor, int origin_x, int origin_y, int logical_w,
                      int logical_h, float rounding, const BarInfo *bar)
{
    if (scene->count <= 0 || logical_w <= 0 || logical_h <= 0)
        return;

    float ground_s[PILE_SEGMENTS_MAX] = {0.0f};
    float ground_e[PILE_SEGMENTS_MAX] = {(float)logical_w};
    int ground_count = 1;
    for (int i = 0; i < count && ground_count > 0; i++) {
        const ClientInfo *c = &clients[i];
        if (!c->visible || c->minimized)
            continue;
        if (strcmp(c->monitor, monitor) != 0)
            continue;
        float top = (float)(c->y - origin_y);
        float bottom = top + (float)c->height;
        if (bottom <= (float)logical_h - PILE_HEIGHT * 1.5f || top >= (float)logical_h)
            continue;
        float cut_s = (float)(c->x - origin_x);
        float cut_e = cut_s + (float)c->width;
        ground_count = cut_segments(ground_s, ground_e, ground_count, cut_s, cut_e);
    }
    place_pile(scene, 0, 0.0f, (float)logical_h, (float)logical_w, PILE_HEIGHT * 1.5f,
               ground_s, ground_e, ground_count);

    int seen[MAX_PILES];
    int seen_count = 0;
    seen[seen_count++] = 0;

    if (bar && bar->width > 0 && bar->height > 0) {
        float bx0 = (float)bar->x;
        float bx1 = (float)(bar->x + bar->width);
        if (bx0 < 0.0f)
            bx0 = 0.0f;
        if (bx1 > (float)logical_w)
            bx1 = (float)logical_w;
        float by = (float)bar->y;
        if (bx1 - bx0 >= PILE_BIN * 3.0f && by >= 1.0f &&
            by <= (float)logical_h - 2.0f) {
            float seg_s[1] = { bx0 };
            float seg_e[1] = { bx1 };
            place_pile(scene, BAR_PILE_KEY, bx0, by, bx1 - bx0, PILE_HEIGHT,
                       seg_s, seg_e, 1);
            if (seen_count < MAX_PILES)
                seen[seen_count++] = BAR_PILE_KEY;
        }
    }

    for (int i = 0; i < count; i++) {
        const ClientInfo *c = &clients[i];
        if (!c->visible || c->minimized || c->fullscreen)
            continue;
        if (strcmp(c->monitor, monitor) != 0)
            continue;
        float local_y = (float)(c->y - origin_y);
        if (local_y < 1.0f || local_y > (float)logical_h - 2.0f)
            continue;
        float inset = rounding * 0.6f;
        float x0 = (float)(c->x - origin_x) + inset;
        float x1 = (float)(c->x + c->width - origin_x) - inset;
        if (x0 < 0.0f)
            x0 = 0.0f;
        if (x1 > (float)logical_w)
            x1 = (float)logical_w;
        if (x1 - x0 < PILE_BIN * 3.0f)
            continue;

        float seg_s[PILE_SEGMENTS_MAX];
        float seg_e[PILE_SEGMENTS_MAX];
        int seg_count = 1;
        seg_s[0] = x0;
        seg_e[0] = x1;

        for (int j = i + 1; j < count && seg_count > 0; j++) {
            const ClientInfo *o = &clients[j];
            if (o->id == c->id || !o->visible || o->minimized)
                continue;
            if (strcmp(o->monitor, monitor) != 0)
                continue;
            float band_top = local_y - PILE_HEIGHT;
            float band_bottom = local_y + 1.0f;
            float o_top = (float)(o->y - origin_y);
            float o_bottom = o_top + (float)o->height;
            if (o_bottom <= band_top || o_top >= band_bottom)
                continue;
            float cut_s = (float)(o->x - origin_x);
            float cut_e = (float)(o->x + o->width - origin_x);
            seg_count = cut_segments(seg_s, seg_e, seg_count, cut_s, cut_e);
        }

        int kept = 0;
        for (int s = 0; s < seg_count; s++) {
            if (seg_e[s] - seg_s[s] >= PILE_BIN * 3.0f) {
                seg_s[kept] = seg_s[s];
                seg_e[kept] = seg_e[s];
                kept++;
            }
        }
        if (kept == 0)
            continue;

        int key = c->id;
        place_pile(scene, key, x0, local_y, x1 - x0, PILE_HEIGHT, seg_s, seg_e, kept);
        if (seen_count < MAX_PILES)
            seen[seen_count++] = key;
    }

    for (int i = scene->pile_count - 1; i >= 0; i--) {
        Pile *pile = &scene->piles[i];
        if (pile->key == 0)
            continue;
        bool is_seen = false;
        for (int s = 0; s < seen_count; s++) {
            if (seen[s] == pile->key) {
                is_seen = true;
                break;
            }
        }
        if (is_seen)
            continue;

        const ClientInfo *owner = NULL;
        for (int j = 0; j < count; j++) {
            if (clients[j].id == pile->key) {
                owner = &clients[j];
                break;
            }
        }
        bool alive_on_monitor = owner && strcmp(owner->monitor, monitor) == 0;
        if (alive_on_monitor) {
            if (pile->present) {
                pile_add_damage(scene, pile);
                pile->present = false;
            }
            continue;
        }
        if (pile->present) {
            pile_add_damage(scene, pile);
            avalanche(scene, pile, 0.0f, 0.0f);
        }
        release_landed(scene, pile->key);
        pile_free(pile);
        scene->piles[i] = scene->piles[scene->pile_count - 1];
        scene->pile_count--;
    }
}

static void pile_deposit(Pile *pile, float x, float area)
{
    if (pile->max_height <= 0.0f)
        return;
    int center = pile_bin_at(pile, x);
    if (center < 0)
        return;
    static const float kernel[7] = {0.06f, 0.12f, 0.2f, 0.24f, 0.2f, 0.12f, 0.06f};
    for (int k = 0; k < 7; k++) {
        int i = center + k - 3;
        if (i < 0 || i >= pile->count || !pile->open[i])
            continue;
        float room = 1.0f - pile->bins[i] / pile->max_height;
        if (room < 0.0f)
            room = 0.0f;
        float value = pile->bins[i] + area * kernel[k] / PILE_BIN * room;
        if (value > pile->max_height)
            value = pile->max_height;
        pile->bins[i] = value;
    }
}

static float pile_land_chance(const Pile *pile)
{
    if (pile->key == 0)
        return PILE_GROUND_CHANCE;
    if (pile->key == BAR_PILE_KEY)
        return PILE_BAR_CHANCE;
    return PILE_LEDGE_CHANCE;
}

static bool try_land(SnowScene *scene, Flake *flake, float foot_before, float foot)
{
    for (int i = 0; i < scene->pile_count; i++) {
        Pile *pile = &scene->piles[i];
        if (!pile->present)
            continue;
        if (flake->x < pile->x || flake->x >= pile->x + pile->width)
            continue;
        float surface = pile->y - snow_pile_height_at(pile, flake->x);
        if (foot_before >= surface || foot < surface)
            continue;
        if (!snow_pile_open_at(pile, flake->x))
            continue;
        float chance = pile_land_chance(pile);
        if (rng_unit(&scene->rng) < chance) {
            pile_deposit(pile, flake->x, 3.14159265f * flake->radius * flake->radius * 0.6f);
            flake->landed = true;
            flake->pile_key = pile->key;
            flake->land_offset = flake->x - pile->x;
            flake->land_age = 0.0f;
            return true;
        }
    }
    return false;
}

static bool debris_try_land(SnowScene *scene, Flake *flake, float foot_before, float foot)
{
    for (int i = 0; i < scene->pile_count; i++) {
        Pile *pile = &scene->piles[i];
        if (!pile->present)
            continue;
        if (flake->x < pile->x || flake->x >= pile->x + pile->width)
            continue;
        float surface = pile->y - snow_pile_height_at(pile, flake->x);
        if (foot_before >= surface || foot < surface)
            continue;
        if (!snow_pile_open_at(pile, flake->x))
            continue;
        float chance = pile_land_chance(pile);
        if (rng_unit(&scene->rng) < chance * 4.0f) {
            pile_deposit(pile, flake->x, 3.14159265f * flake->radius * flake->radius * 0.6f);
            return true;
        }
    }
    return false;
}

static void pile_settle_edge(SnowScene *scene, Pile *pile, int edge, float slide, float smooth,
                             float max_step, bool walled, bool spawn)
{
    int left = (edge > 0 && pile->open[edge - 1]) ? edge - 1 : -1;
    int right = (edge < pile->count && pile->open[edge]) ? edge : -1;
    if (left >= 0 && right >= 0) {
        float diff = pile->bins[left] - pile->bins[right];
        float flow = diff * smooth;
        float adiff = fabsf(diff);
        if (adiff > max_step) {
            float extra = (adiff - max_step) * 0.5f * slide;
            flow += diff > 0.0f ? extra : -extra;
        }
        pile->bins[left] -= flow;
        pile->bins[right] += flow;
    } else if (left >= 0 || right >= 0) {
        int i = left >= 0 ? left : right;
        if (!walled && pile->bins[i] > max_step) {
            float flow = (pile->bins[i] - max_step) * 0.5f * slide;
            pile->bins[i] -= flow;
            pile->shed += flow * PILE_BIN;
            while (pile->shed >= PILE_CLUMP_AREA) {
                pile->shed -= PILE_CLUMP_AREA;
                if (spawn) {
                    float x = pile->x + (float)edge * PILE_BIN;
                    float y = pile->y - rng_range(&scene->rng, 0.0f, PILE_REPOSE * PILE_BIN);
                    spawn_clump(scene, x, y, rng_range(&scene->rng, -12.0f, 12.0f), 10.0f);
                }
            }
        }
    }
}

static void pile_update(SnowScene *scene, Pile *pile, float dt, double time, float growth,
                        float melt_time)
{
    int count = pile->count;
    for (int i = 0; i < count; i++) {
        if (!pile->open[i]) {
            float keep = 1.0f - dt * 6.0f;
            if (keep < 0.0f)
                keep = 0.0f;
            pile->bins[i] *= keep;
            continue;
        }
        float h = pile->bins[i];
        float grow = 0.0f;
        if (pile->max_height > 0.0f && growth > 0.0f) {
            float lump = noise3((pile->x + (float)i * PILE_BIN) / 70.0f,
                                (float)time * 0.02f, pile->y * 0.1f);
            float room = 1.0f - h / pile->max_height;
            if (room < 0.0f)
                room = 0.0f;
            grow = growth * (1.0f + 0.4f * lump) * room;
        }
        float value = h + (grow - h / melt_time - 0.004f) * dt;
        pile->bins[i] = value > 0.0f ? value : 0.0f;
    }

    float max_step = PILE_REPOSE * PILE_BIN;
    float slide = dt * 10.0f;
    if (slide > 0.5f)
        slide = 0.5f;
    float smooth = dt * 0.12f;
    if (smooth > 0.2f)
        smooth = 0.2f;
    bool walled = pile->key == 0;
    bool spawn = pile->present;
    for (int edge = 0; edge <= count; edge++)
        pile_settle_edge(scene, pile, edge, slide, smooth, max_step, walled, spawn);
    for (int edge = count; edge >= 0; edge--)
        pile_settle_edge(scene, pile, edge, slide, smooth, max_step, walled, spawn);
}

/* ---------- Snowballs and snowmen ---------- */

static int ball_root_index(const SnowScene *scene, int index)
{
    int cur = index;
    for (int n = 0; n < MAX_SNOWBALLS; n++) {
        const Snowball *b = &scene->balls[cur];
        int sup = b->support;
        if (sup < 0 || sup >= MAX_SNOWBALLS || !scene->balls[sup].active)
            return cur;
        cur = sup;
    }
    return cur;
}

static int ball_depth(const SnowScene *scene, int index)
{
    int depth = 0;
    int cur = index;
    while (depth < MAX_SNOWBALLS) {
        int sup = scene->balls[cur].support;
        if (sup < 0 || sup >= MAX_SNOWBALLS || !scene->balls[sup].active)
            break;
        depth++;
        cur = sup;
    }
    return depth;
}

static int ball_stack_top(const SnowScene *scene, int root)
{
    int cur = root;
    for (int n = 0; n < MAX_SNOWBALL_STACK + 1; n++) {
        int child = -1;
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            const Snowball *b = &scene->balls[i];
            if (b->active && b->support == cur) {
                child = i;
                break;
            }
        }
        if (child < 0)
            break;
        cur = child;
    }
    return cur;
}

static int ball_stack_size(const SnowScene *scene, int root)
{
    int top = ball_stack_top(scene, root);
    int size = ball_depth(scene, top) + 1;
    if (size > MAX_SNOWBALL_STACK)
        size = MAX_SNOWBALL_STACK;
    return size;
}

static float ball_ground_surface(SnowScene *scene, float x)
{
    const Pile *ground = find_pile(scene, 0);
    if (!ground || !ground->present || ground->count <= 0)
        return (float)scene->height;
    float h = snow_pile_height_at(ground, x);
    if (h < 0.0f)
        h = 0.0f;
    return ground->y - h;
}

static void ball_damage_rect(float x, float y, float r, Rect *out)
{
    float pad = r * BALL_DAMAGE_PAD + 2.0f;
    out->x0 = (int)floorf(x - pad);
    out->y0 = (int)floorf(y - pad);
    out->x1 = (int)ceilf(x + pad);
    out->y1 = (int)ceilf(y + pad);
}

static void ball_rect_union(const Rect *a, const Rect *b, Rect *out)
{
    out->x0 = a->x0 < b->x0 ? a->x0 : b->x0;
    out->y0 = a->y0 < b->y0 ? a->y0 : b->y0;
    out->x1 = a->x1 > b->x1 ? a->x1 : b->x1;
    out->y1 = a->y1 > b->y1 ? a->y1 : b->y1;
}

static void ball_add_damage(SnowScene *scene, Snowball *b)
{
    Rect cur;
    Rect dmg;
    ball_damage_rect(b->x, b->y, b->r, &cur);
    dmg = cur;
    if (b->dmg_valid) {
        Rect old = { b->dmg_x0, b->dmg_y0, b->dmg_x1, b->dmg_y1 };
        ball_rect_union(&old, &cur, &dmg);
    }
    snow_add_damage(scene, (float)dmg.x0, (float)dmg.y0, (float)dmg.x1, (float)dmg.y1);
    b->dmg_x0 = cur.x0;
    b->dmg_y0 = cur.y0;
    b->dmg_x1 = cur.x1;
    b->dmg_y1 = cur.y1;
    b->dmg_angle = b->angle;
    b->dmg_valid = true;
}

static void ball_add_motion_damage(SnowScene *scene, Snowball *b)
{
    Rect cur;
    ball_damage_rect(b->x, b->y, b->r, &cur);
    bool angle_changed = fabsf(b->angle - b->dmg_angle) > 0.02f;
    if (b->dmg_valid && !angle_changed && cur.x0 == b->dmg_x0 &&
        cur.y0 == b->dmg_y0 && cur.x1 == b->dmg_x1 && cur.y1 == b->dmg_y1)
        return;
    ball_add_damage(scene, b);
}

static int ball_free_slot(const SnowScene *scene)
{
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        if (!scene->balls[i].active)
            return i;
    }
    return -1;
}

static void ball_deactivate(SnowScene *scene, int index)
{
    Snowball *b = &scene->balls[index];
    if (!b->active)
        return;
    ball_add_damage(scene, b);
    b->active = false;
    b->support = -1;
    b->dmg_valid = false;
    if (scene->held_ball == index)
        scene->held_ball = -1;
    if (scene->ball_count > 0)
        scene->ball_count--;
}

static bool ball_recycle_oldest_snowman(SnowScene *scene)
{
    uint64_t best = UINT64_MAX;
    int pick = -1;
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        const Snowball *b = &scene->balls[i];
        if (!b->active || b->support >= 0 || i == scene->held_ball)
            continue;
        if (ball_stack_size(scene, i) < MAX_SNOWBALL_STACK)
            continue;
        if (pick < 0 || b->formed_order < best) {
            pick = i;
            best = b->formed_order;
        }
    }
    if (pick < 0)
        return false;
    int remove_idx[MAX_SNOWBALLS];
    int remove_count = 0;
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        if (scene->balls[i].active && ball_root_index(scene, i) == pick)
            remove_idx[remove_count++] = i;
    }
    for (int i = 0; i < remove_count; i++)
        ball_deactivate(scene, remove_idx[i]);
    return true;
}

static int ball_spawn(SnowScene *scene, float x)
{
    int slot = ball_free_slot(scene);
    if (slot < 0)
        return -1;
    Snowball *b = &scene->balls[slot];
    memset(b, 0, sizeof(*b));
    b->active = true;
    b->support = -1;
    b->r = rng_range(&scene->rng, BALL_R_START_MIN, BALL_R_START_MAX);
    if (x < b->r + 2.0f)
        x = b->r + 2.0f;
    float max_x = (float)scene->width - b->r - 2.0f;
    if (max_x < b->r)
        max_x = b->r;
    if (x > max_x)
        x = max_x;
    b->x = x;
    b->prev_x = x;
    b->y = ball_ground_surface(scene, x) - b->r;
    b->prev_y = b->y;
    b->prev_r = b->r;
    scene->ball_count++;
    ball_add_damage(scene, b);
    return slot;
}

static float ball_spawn_x(SnowScene *scene)
{
    float margin = 30.0f;
    float span = (float)scene->width - margin * 2.0f;
    if (span < 10.0f)
        span = 10.0f;
    float best_x = margin + span * 0.5f;
    float best_dist = -1.0f;
    for (int attempt = 0; attempt < 12; attempt++) {
        float x = margin + rng_unit(&scene->rng) * span;
        float min_dist = 1.0e9f;
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            const Snowball *b = &scene->balls[i];
            if (!b->active)
                continue;
            float d = fabsf(x - b->x) - b->r;
            if (d < min_dist)
                min_dist = d;
        }
        if (min_dist > 34.0f)
            return x;
        if (min_dist > best_dist) {
            best_dist = min_dist;
            best_x = x;
        }
    }
    return best_x;
}

static void snowballs_start(SnowScene *scene)
{
    scene->balls_started = true;
    scene->ball_spawn_timer = BALL_SPAWN_INTERVAL * 0.5f;
    static const float fractions[4] = { 0.12f, 0.28f, 0.72f, 0.88f };
    for (int i = 0; i < 4; i++) {
        float x = (float)scene->width * fractions[i] +
                  rng_range(&scene->rng, -18.0f, 18.0f);
        (void)ball_spawn(scene, x);
    }
}

static int ball_count_free(const SnowScene *scene)
{
    int count = 0;
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        const Snowball *b = &scene->balls[i];
        if (!b->active || b->support >= 0)
            continue;
        if (ball_stack_size(scene, i) == 1)
            count++;
    }
    return count;
}

static void ball_spawn_puff(SnowScene *scene, float x, float y)
{
    for (int i = 0; i < 6; i++) {
        float angle = rng_range(&scene->rng, 0.0f, TAU);
        float speed = rng_range(&scene->rng, 25.0f, 70.0f);
        spawn_clump(scene, x + cosf(angle) * 4.0f, y + sinf(angle) * 4.0f,
                    cosf(angle) * speed, sinf(angle) * speed - 20.0f);
    }
}

static void ball_collect_snow(SnowScene *scene, Snowball *ball, float dt)
{
    Pile *ground = find_pile(scene, 0);
    if (!ground || !ground->present)
        return;
    int bin = pile_bin_at(ground, ball->x);
    if (bin < 0 || !ground->open[bin])
        return;
    float speed = fabsf(ball->vx);
    if (speed <= 5.0f)
        return;
    float k = speed * dt / PILE_BIN;
    if (k > 1.0f)
        k = 1.0f;
    float taken = ground->bins[bin] * k;
    if (taken <= 0.0f)
        return;
    ground->bins[bin] -= taken;
    if (ball->r < BALL_R_MAX) {
        float r2 = ball->r * ball->r +
                   taken * PILE_BIN * BALL_GROWTH_FACTOR / 3.14159265f;
        float nr = sqrtf(r2);
        if (nr > BALL_R_MAX)
            nr = BALL_R_MAX;
        ball->r = nr;
    }
}

static bool ball_try_mount(SnowScene *scene, int mover_idx, int target_idx)
{
    if (mover_idx < 0 || mover_idx >= MAX_SNOWBALLS || target_idx < 0 ||
        target_idx >= MAX_SNOWBALLS)
        return false;
    Snowball *mover = &scene->balls[mover_idx];
    if (!mover->active || mover->support >= 0 || mover_idx == target_idx)
        return false;
    int target_root = ball_root_index(scene, target_idx);
    if (target_root == mover_idx || !scene->balls[target_root].active)
        return false;
    int target_stack = ball_stack_size(scene, target_root);
    if (target_stack >= MAX_SNOWBALL_STACK || ball_stack_size(scene, mover_idx) != 1)
        return false;
    int top_idx = ball_stack_top(scene, target_root);
    const Snowball *top = &scene->balls[top_idx];
    if (mover->r > top->r * 1.25f || mover->r < top->r * 0.35f)
        return false;

    mover->support = top_idx;
    mover->vx = 0.0f;
    mover->vy = 0.0f;
    mover->airborne = false;
    mover->x = top->x;
    mover->y = top->y - top->r - mover->r;
    ball_spawn_puff(scene, mover->x, mover->y + mover->r * 0.5f);
    if (target_stack + 1 >= MAX_SNOWBALL_STACK) {
        scene->snowman_seq++;
        for (int k = 0; k < MAX_SNOWBALLS; k++) {
            if (!scene->balls[k].active)
                continue;
            if (ball_root_index(scene, k) == target_root)
                scene->balls[k].formed_order = scene->snowman_seq;
        }
    }
    return true;
}

static bool ball_try_grab(SnowScene *scene)
{
    if (!scene->cursor_valid)
        return false;
    float best = 1.0e9f;
    int pick = -1;
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        const Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        float hit_r = b->r + BALL_GRAB_MARGIN;
        float dx = scene->cursor_x - b->x;
        float dy = scene->cursor_y - b->y;
        float d2 = dx * dx + dy * dy;
        if (d2 > hit_r * hit_r)
            continue;
        float score = d2 / (hit_r * hit_r);
        if (pick < 0 || score < best) {
            pick = i;
            best = score;
        }
    }
    if (pick < 0)
        return false;

    Snowball *b = &scene->balls[pick];
    if (b->support >= 0)
        b->support = -1;
    b->vx = 0.0f;
    b->vy = 0.0f;
    b->airborne = false;
    scene->held_ball = pick;
    scene->held_grab_dx = scene->cursor_x - b->x;
    scene->held_grab_dy = scene->cursor_y - b->y;
    ball_spawn_puff(scene, b->x, b->y + b->r * 0.5f);
    return true;
}

static void ball_drop_held(SnowScene *scene, float cvx, float cvy)
{
    int held = scene->held_ball;
    if (held >= 0 && held < MAX_SNOWBALLS) {
        Snowball *b = &scene->balls[held];
        if (b->active && b->support < 0) {
            float vx = clamp_f(cvx * 0.72f, -BALL_MAX_SPEED, BALL_MAX_SPEED);
            float vy = clamp_f(cvy * 0.72f, -BALL_MAX_SPEED, BALL_MAX_SPEED);
            if (ball_stack_size(scene, held) > 1) {
                vx *= 0.7f;
                vy *= 0.7f;
            }
            b->vx = vx;
            b->vy = vy;
            float ground_y = ball_ground_surface(scene, b->x) - b->r;
            if (b->y < ground_y - 0.75f || vy < -40.0f) {
                b->airborne = true;
            } else {
                b->y = ground_y;
                b->airborne = false;
                b->vy = 0.0f;
            }
            ball_spawn_puff(scene, b->x, b->y + b->r * 0.5f);
        }
    }
    scene->held_ball = -1;
}

void snow_set_pointer(SnowScene *scene, bool down, bool meta)
{
    if (!down)
        scene->pointer_suppressed = false;
    else if (meta)
        scene->pointer_suppressed = true;
    bool want = down && !meta && !scene->pointer_suppressed;
    scene->pointer_meta = meta;
    if (want && !scene->pointer_down) {
        scene->pointer_down = true;
        if (scene->cursor_valid)
            (void)ball_try_grab(scene);
        return;
    }
    if (!want && scene->pointer_down) {
        scene->pointer_down = false;
        ball_drop_held(scene, scene->cursor_vx, scene->cursor_vy);
        return;
    }
    scene->pointer_down = want;
}

static bool ball_step_airborne(SnowScene *scene, int index, float dt)
{
    Snowball *b = &scene->balls[index];
    b->vy += BALL_GRAVITY * dt;
    if (b->vy > BALL_MAX_FALL)
        b->vy = BALL_MAX_FALL;
    b->vx *= expf(-dt / 3.0f);
    float nx = b->x + b->vx * dt;
    float left = b->r;
    float right = (float)scene->width - b->r;
    if (right < left)
        right = left;
    if (nx < left) {
        nx = left;
        if (b->vx < 0.0f)
            b->vx = -b->vx * 0.35f;
    } else if (nx > right) {
        nx = right;
        if (b->vx > 0.0f)
            b->vx = -b->vx * 0.35f;
    }
    b->x = nx;
    b->y += b->vy * dt;
    if (b->y < b->r) {
        b->y = b->r;
        if (b->vy < 0.0f)
            b->vy = 0.0f;
    }

    if (b->vy > -120.0f && ball_stack_size(scene, index) == 1) {
        for (int k = 0; k < MAX_SNOWBALLS; k++) {
            const Snowball *t = &scene->balls[k];
            if (k == index || !t->active || t->support >= 0 ||
                k == scene->held_ball)
                continue;
            int target_stack = ball_stack_size(scene, k);
            if (target_stack >= MAX_SNOWBALL_STACK)
                continue;
            int top_idx = ball_stack_top(scene, k);
            const Snowball *top = &scene->balls[top_idx];
            float dx = b->x - top->x;
            float touch = b->r + top->r;
            float top_edge = top->y - top->r;
            float bottom = b->y + b->r;
            if (fabsf(dx) > touch * 0.8f || b->y >= top->y ||
                bottom < top_edge - 2.0f)
                continue;
            if (ball_try_mount(scene, index, k))
                return true;
            if (bottom > top_edge && b->vy > 0.0f) {
                b->y = top_edge - b->r;
                b->vy = -b->vy * 0.22f;
                b->vx += (dx >= 0.0f ? 1.0f : -1.0f) * 45.0f;
            }
        }
    }

    float ground_y = ball_ground_surface(scene, b->x) - b->r;
    if (b->y >= ground_y) {
        b->y = ground_y;
        if (b->vy > 160.0f)
            ball_spawn_puff(scene, b->x, ground_y + b->r * 0.4f);
        b->vy = 0.0f;
        b->airborne = false;
        if (fabsf(b->vx) < 0.8f)
            b->vx = 0.0f;
    }
    return false;
}

static void balls_collide(SnowScene *scene)
{
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *a = &scene->balls[i];
        if (!a->active || a->support >= 0)
            continue;
        for (int j = i + 1; j < MAX_SNOWBALLS; j++) {
            Snowball *b = &scene->balls[j];
            if (!b->active || b->support >= 0)
                continue;
            if (i == scene->held_ball || j == scene->held_ball)
                continue;
            /* A ball in the air passes over others and lets ball_step_airborne
             * decide whether it lands on top or keeps falling. */
            if (a->airborne || b->airborne)
                continue;
            if (a->support >= 0)
                break;
            int stack_a = ball_stack_size(scene, i);
            int stack_b = ball_stack_size(scene, j);
            float touch = 2.0f * sqrtf(a->r * b->r);
            float dist = fabsf(a->x - b->x);
            if (dist >= touch)
                continue;
            bool a_moving = fabsf(a->vx) > BALL_COLLIDE_SPEED;
            bool b_moving = fabsf(b->vx) > BALL_COLLIDE_SPEED;
            if (a_moving != b_moving) {
                Snowball *mover = a_moving ? a : b;
                Snowball *target = a_moving ? b : a;
                int target_idx = a_moving ? j : i;
                int mover_stack = a_moving ? stack_a : stack_b;
                int target_stack = a_moving ? stack_b : stack_a;
                bool toward = (mover->x < target->x && mover->vx > 0.0f) ||
                              (mover->x > target->x && mover->vx < 0.0f);
                int target_top = ball_stack_top(scene, target_idx);
                float top_r = scene->balls[target_top].r;
                bool fits = mover_stack == 1 && target_stack < MAX_SNOWBALL_STACK &&
                            mover->r <= top_r * 1.25f && mover->r >= top_r * 0.35f;
                if (toward && fits) {
                    mover->support = target_top;
                    mover->vx = 0.0f;
                    mover->x = scene->balls[target_top].x;
                    mover->y = scene->balls[target_top].y -
                               scene->balls[target_top].r - mover->r;
                    ball_spawn_puff(scene, mover->x, mover->y + mover->r * 0.5f);
                    if (target_stack + 1 >= MAX_SNOWBALL_STACK) {
                        scene->snowman_seq++;
                        for (int k = 0; k < MAX_SNOWBALLS; k++) {
                            if (!scene->balls[k].active)
                                continue;
                            if (ball_root_index(scene, k) == target_idx)
                                scene->balls[k].formed_order = scene->snowman_seq;
                        }
                    }
                    if (a_moving)
                        break;
                    continue;
                }
                if (mover->x < target->x) {
                    mover->x = target->x - touch;
                    if (mover->vx > 0.0f)
                        mover->vx = -mover->vx * 0.35f;
                } else if (mover->x > target->x) {
                    mover->x = target->x + touch;
                    if (mover->vx < 0.0f)
                        mover->vx = -mover->vx * 0.35f;
                } else {
                    mover->vx = -mover->vx * 0.35f;
                }
            } else if (a_moving && b_moving) {
                float va = a->vx;
                float vb = b->vx;
                a->vx = vb * 0.7f;
                b->vx = va * 0.7f;
                float mid = (a->x + b->x) * 0.5f;
                float half = touch * 0.5f;
                if (a->x <= b->x) {
                    a->x = mid - half;
                    b->x = mid + half;
                } else {
                    a->x = mid + half;
                    b->x = mid - half;
                }
                float max_x = (float)scene->width;
                if (a->x < a->r)
                    a->x = a->r;
                if (b->x < b->r)
                    b->x = b->r;
                if (a->x > max_x - a->r)
                    a->x = max_x - a->r;
                if (b->x > max_x - b->r)
                    b->x = max_x - b->r;
            } else if (a->x != b->x) {
                if (a->x < b->x)
                    a->x = b->x - touch;
                else
                    b->x = a->x - touch;
                if (a->x < a->r)
                    a->x = a->r;
                if (a->x > (float)scene->width - a->r)
                    a->x = (float)scene->width - a->r;
            }
        }
    }
}

static void snow_step_balls(SnowScene *scene, const Config *cfg, float dt)
{
    if (!cfg->snowmen || scene->width <= 0 || scene->height <= 0)
        return;
    if (!scene->balls_started)
        snowballs_start(scene);

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        b->prev_x = b->x;
        b->prev_y = b->y;
        b->prev_r = b->r;
        b->prev_angle = b->angle;
        if (b->kick_cd > 0.0f) {
            b->kick_cd -= dt;
            if (b->kick_cd < 0.0f)
                b->kick_cd = 0.0f;
        }
    }

    if (scene->held_ball >= 0) {
        int held = scene->held_ball;
        Snowball *hb = &scene->balls[held];
        if (!hb->active || !scene->pointer_down || scene->pointer_meta) {
            ball_drop_held(scene, 0.0f, 0.0f);
        } else if (scene->cursor_valid) {
            float nx = scene->cursor_x - scene->held_grab_dx;
            float ny = scene->cursor_y - scene->held_grab_dy;
            float left = hb->r;
            float right = (float)scene->width - hb->r;
            if (right < left)
                right = left;
            if (nx < left)
                nx = left;
            else if (nx > right)
                nx = right;
            float ground_y = ball_ground_surface(scene, nx) - hb->r;
            if (ny > ground_y)
                ny = ground_y;
            if (ny < hb->r)
                ny = hb->r;
            float moved = nx - hb->x;
            hb->x = nx;
            hb->y = ny;
            hb->angle += moved / hb->r * 0.35f;
            hb->vx = 0.0f;
            hb->vy = 0.0f;
            hb->airborne = false;
        } else {
            ball_drop_held(scene, 0.0f, 0.0f);
        }
    }
    scene->cursor_moved = false;

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active || b->support >= 0 || i == scene->held_ball)
            continue;
        if (b->airborne) {
            (void)ball_step_airborne(scene, i, dt);
            if (!b->active || b->support >= 0 || b->airborne)
                continue;
        }
        int stack = ball_stack_size(scene, i);
        float tau = stack > 1 ? BALL_STACK_FRICTION_TAU : BALL_FRICTION_TAU;
        b->vx *= expf(-dt / tau);
        if (fabsf(b->vx) < 0.8f)
            b->vx = 0.0f;
        if (stack == 1)
            ball_collect_snow(scene, b, dt);
        float nx = b->x + b->vx * dt;
        float left = b->r;
        float right = (float)scene->width - b->r;
        if (right < left)
            right = left;
        if (nx < left) {
            nx = left;
            if (b->vx < 0.0f)
                b->vx = -b->vx * 0.35f;
        } else if (nx > right) {
            nx = right;
            if (b->vx > 0.0f)
                b->vx = -b->vx * 0.35f;
        }
        float moved = nx - b->x;
        b->x = nx;
        b->angle += moved / b->r;
        b->y = ball_ground_surface(scene, b->x) - b->r;
    }

    balls_collide(scene);

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active || b->support >= 0 || i == scene->held_ball || b->airborne)
            continue;
        b->y = ball_ground_surface(scene, b->x) - b->r;
    }

    for (int depth = 1; depth < MAX_SNOWBALL_STACK; depth++) {
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            Snowball *b = &scene->balls[i];
            if (!b->active || b->support < 0)
                continue;
            if (ball_depth(scene, i) != depth)
                continue;
            int sup = b->support;
            if (sup < 0 || sup >= MAX_SNOWBALLS || !scene->balls[sup].active) {
                b->support = -1;
                b->y = ball_ground_surface(scene, b->x) - b->r;
                continue;
            }
            Snowball *s = &scene->balls[sup];
            b->x = s->x;
            b->y = s->y - s->r - b->r;
            b->angle += (s->x - s->prev_x) / b->r;
        }
    }

    if (scene->ball_spawn_timer > 0.0f)
        scene->ball_spawn_timer -= dt;
    if (ball_count_free(scene) < BALL_FREE_TARGET && scene->ball_spawn_timer <= 0.0f) {
        if (ball_free_slot(scene) < 0)
            (void)ball_recycle_oldest_snowman(scene);
        if (ball_free_slot(scene) >= 0) {
            float sx = ball_spawn_x(scene);
            (void)ball_spawn(scene, sx);
            scene->ball_spawn_timer = BALL_SPAWN_INTERVAL;
        } else {
            scene->ball_spawn_timer = 1.0f;
        }
    }

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        bool moved = fabsf(b->x - b->prev_x) > 0.0005f ||
                     fabsf(b->y - b->prev_y) > 0.0005f ||
                     fabsf(b->r - b->prev_r) > 0.0005f ||
                     fabsf(b->angle - b->prev_angle) > 0.0005f;
        if (moved)
            ball_add_motion_damage(scene, b);
    }
}

/* ---------- Scene lifecycle ---------- */

void snow_init(SnowScene *scene, int width, int height, int count, uint64_t seed)
{
    memset(scene, 0, sizeof(*scene));
    scene->width = width;
    scene->height = height;
    scene->count = count;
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

void snow_step(SnowScene *scene, const Config *cfg, float dt, double time)
{
    float t = (float)time;
    float base = cfg->wind;
    float slow = 0.65f + 0.35f * sinf(t * 0.13f + 0.4f);
    float gust_env = 0.5f + 0.5f * sinf(t * 0.093f + 1.1f);
    float gust = gust_env * gust_env *
                 (0.65f * sinf(t * 0.37f + 0.2f) + 0.35f * sinf(t * 0.61f + 2.0f));
    float wind = base * (slow + 0.85f * gust);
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
            if (!pile || !pile->present ||
                !snow_pile_open_at(pile, pile->x + f->land_offset)) {
                f->landed = false;
                f->vx = 0.0f;
                f->vy = 0.0f;
                continue;
            }
            f->x = pile->x + f->land_offset;
            f->y = pile->y - snow_pile_height_at(pile, f->x) - f->radius * 0.35f;
            f->land_age += dt / PILE_SETTLE_TIME;
            if (f->land_age >= 1.0f)
                spawn_flake(f, scene, false, f->layer);
            continue;
        }

        float sway_v = f->sway * f->sway_rate * cosf(t * f->sway_rate + f->phase);
        float target_vx = wind * (0.75f + 0.25f * f->depth) + sway_v;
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
            try_land(scene, f, foot_before, foot))
            continue;

        if (f->y > bottom)
            spawn_flake(f, scene, false, f->layer);
    }

    for (int i = 0; i < scene->debris_count;) {
        Flake *f = &scene->debris[i];
        f->prev_x = f->x;
        f->prev_y = f->y;
        float target_vx = wind * (0.75f + 0.25f * f->depth);
        f->vx += (target_vx - f->vx) * f->drag_x;
        f->vy += (f->fall - f->vy) * f->drag_y;
        cursor_affect(has_cursor, cursor_x, cursor_y, cursor_vx, cursor_vy, radius, dt,
                      f->x, f->y, &f->vx, &f->vy);
        float foot_before = f->y + f->radius * 0.5f;
        f->x += f->vx * dt;
        f->y += f->vy * dt;
        f->life -= dt;
        float foot = f->y + f->radius * 0.5f;
        bool landed = f->vy > 0.0f && debris_try_land(scene, f, foot_before, foot);
        if (landed || f->life <= 0.0f || f->y > (float)scene->height + 10.0f) {
            scene->debris[i] = scene->debris[scene->debris_count - 1];
            scene->debris_count--;
            continue;
        }
        i++;
    }

    /* Sweeping the pointer through lying snow knocks it off. */
    if (has_cursor) {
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
                float knocked = 0.0f;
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
                    knocked += taken * PILE_BIN;
                }
                pile->shed += knocked;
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
            pile->reveal += pdt / 0.5f;
            if (pile->reveal > 1.0f)
                pile->reveal = 1.0f;
            float g = (pile->present && pile->max_height > 0.0f) ? growth : 0.0f;
            pile_update(scene, pile, pdt, time, g, melt_time);
        }
    }
}
