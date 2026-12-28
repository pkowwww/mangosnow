#include "snow_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void pile_deposit(Pile *pile, float x, float area)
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
        if (pile->cut)
            pile->cut[i] = 0;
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

bool try_land(SnowScene *scene, const Config *cfg, Flake *flake, float foot_before,
              float foot)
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
            snow_fx_land_puff(scene, cfg, flake->x, surface, flake->radius, false);
            return true;
        }
    }
    return false;
}

bool debris_try_land(SnowScene *scene, const Config *cfg, Flake *flake, float foot_before,
                     float foot)
{
    Pile *best = NULL;
    float best_surface = 0.0f;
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
        if (!best || surface < best_surface) {
            best = pile;
            best_surface = surface;
        }
    }
    if (!best)
        return false;
    float area = flake->area > 0.5f
                     ? flake->area
                     : 3.14159265f * flake->radius * flake->radius * 0.6f;
    pile_deposit(best, flake->x, area);
    snow_fx_land_puff(scene, cfg, flake->x, best_surface, flake->radius, true);
    return true;
}

static void pile_settle_edge(SnowScene *scene, Pile *pile, int edge, float slide,
                             float max_step, bool walled, bool spawn)
{
    int left = (edge > 0 && pile->open[edge - 1]) ? edge - 1 : -1;
    int right = (edge < pile->count && pile->open[edge]) ? edge : -1;
    if (left >= 0 && right >= 0) {
        if ((pile->cut && (pile->cut[left] || pile->cut[right])))
            return;
        float diff = pile->bins[left] - pile->bins[right];
        float adiff = fabsf(diff);
        if (adiff <= max_step)
            return;
        if ((diff > 0.0f && pile->bins[right] < max_step) ||
            (diff < 0.0f && pile->bins[left] < max_step))
            return;
        float excess = (adiff - max_step) * 0.5f * slide;
        float flow = diff > 0.0f ? excess : -excess;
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

void pile_update(SnowScene *scene, Pile *pile, float dt, double time, float growth,
                        float melt_time)
{
    int count = pile->count;
    for (int i = 0; i < count; i++) {
        if (!pile->open[i]) {
            if (pile->key == 0)
                continue;
            pile->bins[i] = 0.0f;
            continue;
        }
        float h = pile->bins[i];
        float grow = 0.0f;
        if (pile->max_height > 0.0f && growth > 0.0f &&
            (!pile->cut || pile->cut[i] == 0)) {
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
    bool walled = pile->key == 0;
    bool spawn = pile->present;
    for (int edge = 0; edge <= count; edge++)
        pile_settle_edge(scene, pile, edge, slide, max_step, walled, spawn);
    for (int edge = count; edge >= 0; edge--)
        pile_settle_edge(scene, pile, edge, slide, max_step, walled, spawn);
}
