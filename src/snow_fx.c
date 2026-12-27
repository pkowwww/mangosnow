#include "snow_internal.h"

#include <math.h>
#include <string.h>

/* ---------- Cosmetic particles (sparkles, puffs, dust, drifts) ---------- */

static int fx_kind_count(const SnowScene *scene, FxKind kind)
{
    int n = 0;
    for (int i = 0; i < scene->fx_count; i++) {
        if (scene->fx[i].active && scene->fx[i].kind == kind)
            n++;
    }
    return n;
}

static FxParticle *fx_alloc(SnowScene *scene, FxKind kind, int kind_max)
{
    if (scene->fx_count >= MAX_FX || fx_kind_count(scene, kind) >= kind_max)
        return NULL;
    FxParticle *p = &scene->fx[scene->fx_count++];
    memset(p, 0, sizeof(*p));
    p->kind = kind;
    p->active = true;
    return p;
}

static int rand_int(uint64_t *rng, int n)
{
    if (n <= 1)
        return 0;
    int v = (int)(rng_unit(rng) * (float)n);
    if (v < 0)
        v = 0;
    else if (v >= n)
        v = n - 1;
    return v;
}

static int pile_has_snow(const Pile *pile)
{
    if (!pile->present || pile->reveal <= 0.15f || pile->count <= 0)
        return 0;
    for (int i = 0; i < pile->count; i++) {
        if (pile->open[i] && pile->bins[i] > 0.25f)
            return 1;
    }
    return 0;
}

static bool pile_sample_surface(SnowScene *scene, Pile *pile, float *out_x, float *out_y)
{
    if (pile->count <= 0)
        return false;
    int start = rand_int(&scene->rng, pile->count);
    for (int tries = 0; tries < 10; tries++) {
        int i = (start + tries * 7) % pile->count;
        if (!pile->open[i] || pile->bins[i] <= 0.25f)
            continue;
        float x = pile->x + ((float)i + rng_range(&scene->rng, 0.15f, 0.85f)) * PILE_BIN;
        if (!snow_pile_spans_x(pile, x))
            continue;
        float h = snow_pile_height_at(pile, x);
        if (h <= 0.2f)
            continue;
        *out_x = x;
        *out_y = pile->y - h;
        return true;
    }
    return false;
}

void snow_fx_land_puff(SnowScene *scene, const Config *cfg, float x, float y, float size,
                       bool debris)
{
    if (!cfg->life.enabled || !cfg->life.puffs || cfg->life.puff_intensity <= 0.0f)
        return;
    if (size <= 0.0f)
        size = 3.0f;
    float scale = 0.65f + size * 0.08f;
    int count = debris ? 3 : (size > 4.0f ? 2 : 1);
    if (cfg->life.puff_intensity < 0.35f)
        count = 1;
    float base_alpha = 0.26f * cfg->life.puff_intensity * (debris ? 1.35f : 1.0f);
    if (base_alpha > 0.65f)
        base_alpha = 0.65f;
    for (int i = 0; i < count; i++) {
        FxParticle *p = fx_alloc(scene, FX_PUFF, MAX_PUFFS);
        if (!p)
            return;
        p->x = x + rng_range(&scene->rng, -size * 0.35f, size * 0.35f);
        p->y = y - rng_range(&scene->rng, 0.0f, 1.2f);
        p->prev_x = p->x;
        p->prev_y = p->y;
        p->vx = rng_range(&scene->rng, -24.0f, 24.0f) * scale;
        p->vy = -rng_range(&scene->rng, 7.0f, 22.0f) * scale;
        p->radius0 = rng_range(&scene->rng, 0.9f, 1.7f) * scale;
        p->radius = p->radius0;
        p->grow = rng_range(&scene->rng, 5.0f, 10.0f) * scale;
        p->alpha = base_alpha;
        p->life = rng_range(&scene->rng, 0.35f, 0.65f);
        p->phase = rng_range(&scene->rng, 0.0f, TAU);
        p->drag = 3.5f;
        p->gravity = 18.0f;
        p->tint = 0;
    }
}

static bool spawn_sparkle(SnowScene *scene, const Config *cfg)
{
    if (!cfg->sparkles.enabled || cfg->sparkles.density <= 0.0f ||
        cfg->sparkles.intensity <= 0.0f)
        return false;
    if (scene->pile_count <= 0)
        return false;
    for (int tries = 0; tries < 8; tries++) {
        int pi = rand_int(&scene->rng, scene->pile_count);
        Pile *pile = &scene->piles[pi];
        if (!pile_has_snow(pile))
            continue;
        float x;
        float y;
        if (!pile_sample_surface(scene, pile, &x, &y))
            continue;
        FxParticle *p = fx_alloc(scene, FX_SPARKLE, MAX_GLINTS);
        if (!p)
            return false;
        float speed = clamp_f(cfg->sparkles.speed, 0.25f, 3.0f);
        p->x = x;
        p->y = y - rng_range(&scene->rng, 1.0f, 3.0f);
        p->prev_x = p->x;
        p->prev_y = p->y;
        p->radius = rng_range(&scene->rng, 1.2f, 2.3f) * clamp_f(cfg->sparkles.size, 0.4f, 4.0f);
        p->alpha = clamp_f(0.7f * cfg->sparkles.intensity, 0.0f, 1.0f);
        p->life = rng_range(&scene->rng, 0.8f, 1.6f) / clamp_f(speed, 0.5f, 2.0f);
        p->phase = rng_range(&scene->rng, 0.0f, TAU);
        p->drag = speed;
        p->pile_key = pile->key;
        p->tint = rng_unit(&scene->rng) < 0.3f ? 1u : 0u;
        return true;
    }
    return false;
}

static bool spawn_drift(SnowScene *scene, const Config *cfg, float wind)
{
    if (!cfg->drifts.enabled || cfg->drifts.intensity <= 0.0f ||
        fabsf(wind) < cfg->drifts.wind_threshold || fabsf(wind) < 0.5f)
        return false;
    if (scene->pile_count <= 0)
        return false;
    Pile *ground = find_pile(scene, 0);
    bool ground_snow = ground && pile_has_snow(ground);
    for (int tries = 0; tries < 8; tries++) {
        Pile *pile = ground_snow ? ground : &scene->piles[rand_int(&scene->rng, scene->pile_count)];
        if (!pile_has_snow(pile))
            continue;
        float x;
        float y;
        if (!pile_sample_surface(scene, pile, &x, &y))
            continue;
        FxParticle *p = fx_alloc(scene, FX_STREAM, MAX_STREAMS);
        if (!p)
            return false;
        float height = clamp_f(cfg->drifts.height, 0.25f, 4.0f);
        float intensity = clamp_f(cfg->drifts.intensity, 0.2f, 4.0f);
        p->x = x + rng_range(&scene->rng, -8.0f, 8.0f);
        p->y = y - rng_range(&scene->rng, 0.8f, 3.0f) * height;
        p->prev_x = p->x;
        p->prev_y = p->y;
        p->vx = wind * 0.55f * clamp_f(cfg->drifts.speed, 0.1f, 5.0f) *
                rng_range(&scene->rng, 0.75f, 1.2f);
        p->vy = 0.0f;
        p->radius = rng_range(&scene->rng, 0.8f, 1.4f) * clamp_f(height, 0.5f, 2.5f);
        p->radius0 = p->radius;
        p->length = rng_range(&scene->rng, 20.0f, 48.0f) * clamp_f(intensity, 0.4f, 3.0f) *
                    clamp_f(height, 0.5f, 2.5f);
        p->alpha = clamp_f(0.20f * intensity, 0.0f, 0.5f);
        p->life = rng_range(&scene->rng, 0.7f, 1.35f);
        p->phase = rng_range(&scene->rng, 0.0f, TAU);
        p->drag = 0.8f;
        p->gravity = 0.0f;
        p->tint = 0;
        return true;
    }
    return false;
}

static bool spawn_dust(SnowScene *scene, const Config *cfg, float cursor_speed)
{
    if (!cfg->life.enabled || !cfg->life.cursor_trail || cfg->life.trail_intensity <= 0.0f)
        return false;
    FxParticle *p = fx_alloc(scene, FX_DUST, MAX_DUST);
    if (!p)
        return false;
    float intensity = cfg->life.trail_intensity;
    p->x = scene->cursor_x - scene->cursor_vx * 0.03f +
           rng_range(&scene->rng, -3.0f, 3.0f);
    p->y = scene->cursor_y - scene->cursor_vy * 0.03f +
           rng_range(&scene->rng, -3.0f, 3.0f);
    p->prev_x = p->x;
    p->prev_y = p->y;
    p->vx = scene->cursor_vx * 0.12f + rng_range(&scene->rng, -12.0f, 12.0f);
    p->vy = scene->cursor_vy * 0.10f + rng_range(&scene->rng, -16.0f, 6.0f);
    p->radius0 = rng_range(&scene->rng, 0.9f, 2.0f) *
                 (0.75f + clamp_f(intensity, 0.0f, 2.5f) * 0.25f);
    p->radius = p->radius0;
    p->alpha = clamp_f(0.26f * intensity, 0.0f, 0.55f);
    p->life = rng_range(&scene->rng, 0.35f, 0.72f);
    p->phase = rng_range(&scene->rng, 0.0f, TAU);
    p->drag = 2.0f;
    p->gravity = 32.0f;
    p->tint = (cursor_speed > 240.0f && rng_unit(&scene->rng) < 0.25f) ? 1u : 0u;
    return true;
}

void snow_fx_step(SnowScene *scene, const Config *cfg, float dt, double time, float wind)
{
    (void)time;
    int out = 0;
    for (int i = 0; i < scene->fx_count; i++) {
        FxParticle *p = &scene->fx[i];
        if (!p->active)
            continue;
        switch (p->kind) {
        case FX_SPARKLE:
            if (!cfg->sparkles.enabled) {
                p->active = false;
                continue;
            }
            break;
        case FX_PUFF:
            if (!cfg->life.enabled || !cfg->life.puffs) {
                p->active = false;
                continue;
            }
            break;
        case FX_DUST:
            if (!cfg->life.enabled || !cfg->life.cursor_trail) {
                p->active = false;
                continue;
            }
            break;
        case FX_STREAM:
            if (!cfg->drifts.enabled) {
                p->active = false;
                continue;
            }
            break;
        default:
            p->active = false;
            continue;
        }

        p->prev_x = p->x;
        p->prev_y = p->y;
        p->age += dt;
        if (p->age >= p->life) {
            p->active = false;
            continue;
        }

        float drag = 1.0f - expf(-p->drag * dt);
        if (p->kind == FX_SPARKLE) {
            Pile *pile = find_pile(scene, p->pile_key);
            if (!pile || !pile->present || !snow_pile_open_at(pile, p->x)) {
                p->active = false;
                continue;
            }
            float h = snow_pile_height_at(pile, p->x);
            if (h <= 0.15f) {
                p->active = false;
                continue;
            }
            p->y = pile->y - h - 1.2f;
        } else if (p->kind == FX_STREAM) {
            float target_vx = wind * 0.55f * clamp_f(cfg->drifts.speed, 0.1f, 5.0f);
            p->vx += (target_vx - p->vx) * drag;
            p->x += p->vx * dt;
            p->phase += dt * 2.0f;
        } else {
            float target_vx = wind * (p->kind == FX_PUFF ? 0.10f : 0.04f);
            p->vx += (target_vx - p->vx) * drag;
            p->vy += p->gravity * dt;
            p->x += p->vx * dt;
            p->y += p->vy * dt;
            if (p->kind == FX_PUFF)
                p->radius += p->grow * dt;
        }

        float margin = 96.0f;
        if (p->x < -margin || p->x > (float)scene->width + margin ||
            p->y < -margin || p->y > (float)scene->height + margin) {
            p->active = false;
            continue;
        }
        scene->fx[out++] = *p;
    }
    scene->fx_count = out;

    if (cfg->sparkles.enabled && cfg->sparkles.density > 0.0f &&
        cfg->sparkles.intensity > 0.0f) {
        int snow_piles = 0;
        for (int i = 0; i < scene->pile_count && snow_piles < 4; i++) {
            if (pile_has_snow(&scene->piles[i]))
                snow_piles++;
        }
        if (snow_piles > 0) {
            scene->sparkle_accum += dt * cfg->sparkles.density * (float)snow_piles * 2.2f;
            if (scene->sparkle_accum > 4.0f)
                scene->sparkle_accum = 4.0f;
            while (scene->sparkle_accum >= 1.0f) {
                if (!spawn_sparkle(scene, cfg)) {
                    scene->sparkle_accum = 0.0f;
                    break;
                }
                scene->sparkle_accum -= 1.0f;
            }
        }
    }

    if (cfg->drifts.enabled && cfg->drifts.intensity > 0.0f) {
        float speed_abs = fabsf(wind);
        if (speed_abs >= cfg->drifts.wind_threshold && speed_abs >= 0.5f) {
            float ratio = speed_abs / fmaxf(cfg->drifts.wind_threshold, 1.0f);
            float rate = clamp_f(ratio, 0.5f, 2.5f) * 4.0f * cfg->drifts.intensity;
            scene->drift_accum += dt * rate;
            if (scene->drift_accum > 4.0f)
                scene->drift_accum = 4.0f;
            while (scene->drift_accum >= 1.0f) {
                if (!spawn_drift(scene, cfg, wind)) {
                    scene->drift_accum = 0.0f;
                    break;
                }
                scene->drift_accum -= 1.0f;
            }
        } else {
            scene->drift_accum = 0.0f;
        }
    }

    if (cfg->life.enabled && cfg->life.cursor_trail && scene->cursor_valid) {
        float cursor_speed = sqrtf(scene->cursor_vx * scene->cursor_vx +
                                   scene->cursor_vy * scene->cursor_vy);
        if (cursor_speed >= 80.0f) {
            float ratio = clamp_f(cursor_speed / 320.0f, 0.35f, 2.5f);
            float rate = ratio * 26.0f * cfg->life.trail_intensity;
            scene->trail_accum += dt * rate;
            if (scene->trail_accum > 4.0f)
                scene->trail_accum = 4.0f;
            while (scene->trail_accum >= 1.0f) {
                if (!spawn_dust(scene, cfg, cursor_speed)) {
                    scene->trail_accum = 0.0f;
                    break;
                }
                scene->trail_accum -= 1.0f;
            }
        } else {
            scene->trail_accum = 0.0f;
        }
    } else {
        scene->trail_accum = 0.0f;
    }
}
