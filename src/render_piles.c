#include "mangosnow.h"
#include "render_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

/* ---------- Pile rasteriser ---------- */

static float pile_smoothed_height(const Pile *pile, int i)
{
    bool walled = pile->key == 0;
    if (i < 0 || i >= pile->count)
        return 0.0f;
    float at_i = pile->open[i] ? pile->bins[i] : 0.0f;
    float before;
    if (i > 0)
        before = pile->open[i - 1] ? pile->bins[i - 1] : 0.0f;
    else
        before = walled ? pile->bins[i] : 0.0f;
    float after;
    if (i + 1 < pile->count)
        after = pile->open[i + 1] ? pile->bins[i + 1] : 0.0f;
    else
        after = walled ? pile->bins[i] : 0.0f;
    return 0.25f * before + 0.5f * at_i + 0.25f * after;
}

static inline float pile_boundary_height(const Pile *pile, int k)
{
    bool walled = pile->key == 0;
    if (pile->count <= 0)
        return 0.0f;
    if (k <= 0)
        return walled ? pile_smoothed_height(pile, 0) : 0.0f;
    if (k >= pile->count)
        return walled ? pile_smoothed_height(pile, pile->count - 1) : 0.0f;
    if (!pile->open[k - 1] || !pile->open[k])
        return 0.0f;
    return 0.5f * (pile_smoothed_height(pile, k - 1) + pile_smoothed_height(pile, k));
}

static inline float pile_organic_height(const Pile *pile, int k, float frac)
{
    if (k < 0 || k >= pile->count || !pile->open[k])
        return 0.0f;
    float hk = pile_smoothed_height(pile, k);
    if (hk <= 0.001f)
        return 0.0f;
    float left_h = hk;
    float right_h = hk;
    if (k > 0 && pile->open[k - 1])
        left_h = 0.5f * (pile_smoothed_height(pile, k - 1) + hk);
    if (k + 1 < pile->count && pile->open[k + 1])
        right_h = 0.5f * (hk + pile_smoothed_height(pile, k + 1));
    return left_h + (right_h - left_h) * frac;
}

static float pile_hash(int32_t i, int32_t seed)
{
    uint32_t h = (uint32_t)i * 0x8da6b343u ^ (uint32_t)seed * 0xd8163841u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (float)(h & 0xffffu) / 32767.5f - 1.0f;
}

static float pile_noise(float x, int32_t seed)
{
    float fl = floorf(x);
    int32_t i = (int32_t)fl;
    float f = x - fl;
    float u = f * f * (3.0f - 2.0f * f);
    float a = pile_hash(i, seed);
    float b = pile_hash(i + 1, seed);
    return a + (b - a) * u;
}

void pile_blend_pixel(uint32_t *dst, uint32_t a, uint32_t sr, uint32_t sg, uint32_t sb)
{
    if (a == 0)
        return;
    uint32_t out = *dst;
    if (out == 0) {
        *dst = (a << 24) | (sr << 16) | (sg << 8) | sb;
        return;
    }
    uint32_t inv = 255u - a;
    uint32_t dr = (out >> 16) & 0xffu;
    uint32_t dg = (out >> 8) & 0xffu;
    uint32_t db = out & 0xffu;
    uint32_t da = (out >> 24) & 0xffu;
    uint32_t r = sr + (dr * inv + 127u) / 255u;
    uint32_t g = sg + (dg * inv + 127u) / 255u;
    uint32_t b = sb + (db * inv + 127u) / 255u;
    uint32_t na = a + (da * inv + 127u) / 255u;
    *dst = (na << 24) | (r << 16) | (g << 8) | b;
}

void draw_piles_region(const Output *o, Buffer *b, const Rect *clip)
{
    const SnowScene *scene = &o->snow;
    const Config *cfg = &o->app->cfg;
    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float feather = PILE_FEATHER * scale_y;
    float shade_depth = PILE_SHADE_DEPTH * scale_y;
    bool organic = cfg->pile_edges.enabled;
    float irregularity = organic ? cfg->pile_edges.irregularity : 0.0f;
    float overhang = organic ? cfg->pile_edges.overhang : 0.0f;
    float crest = organic ? cfg->pile_edges.crest : 0.0f;
    float wind = cfg->wind;
    float wind_amt = 0.0f;
    if (organic && crest > 0.0f && fabsf(wind) > 0.01f) {
        wind_amt = fabsf(wind) / 30.0f;
        if (wind_amt < 0.15f)
            wind_amt = 0.15f;
        else if (wind_amt > 1.0f)
            wind_amt = 1.0f;
    }
    float overhang_r = overhang * 7.0f;
    float pad_x = organic ? overhang_r + irregularity * 0.35f + 1.5f : 0.0f;
    float pad_y_top = organic ? PILE_RENDER_PAD_TOP * scale_y : 0.0f;
    float pad_y_bottom = organic ? PILE_RENDER_PAD_BOTTOM * scale_y : 0.0f;
    int overhang_bins = overhang_r > 0.01f ? (int)ceilf((overhang_r + 4.0f) / 4.0f) : 0;
    float light_r = (float)cfg->colors.pile_light.r;
    float light_g = (float)cfg->colors.pile_light.g;
    float light_b = (float)cfg->colors.pile_light.b;
    float shadow_r = (float)cfg->colors.pile_shadow.r;
    float shadow_g = (float)cfg->colors.pile_shadow.g;
    float shadow_b = (float)cfg->colors.pile_shadow.b;

    for (int pi = 0; pi < scene->pile_count; pi++) {
        const Pile *pile = &scene->piles[pi];
        if (!pile->present || pile->reveal <= 0.001f || pile->count <= 0)
            continue;

        float base_opacity = PILE_OPACITY * pile->reveal;
        float px0 = pile->x * scale_x;
        float px1 = (pile->x + pile->width) * scale_x;
        float py_ledge = pile->y * scale_y;
        float py_base = (pile->y + 0.5f) * scale_y;
        float py_top = (pile->y - pile->max_height) * scale_y - feather;
        Rect bounds;
        bounds.x0 = (int)floorf(px0 - pad_x * scale_x) - 1;
        bounds.y0 = (int)floorf(py_top - pad_y_top);
        bounds.x1 = (int)ceilf(px1 + pad_x * scale_x) + 1;
        bounds.y1 = (int)ceilf(py_base + pad_y_bottom) + 1;
        if (bounds.x1 <= clip->x0 || bounds.x0 >= clip->x1 || bounds.y1 <= clip->y0 ||
            bounds.y0 >= clip->y1)
            continue;

        int ix0 = bounds.x0 > clip->x0 ? bounds.x0 : clip->x0;
        int ix1 = bounds.x1 < clip->x1 ? bounds.x1 : clip->x1;
        int iy0 = bounds.y0 > clip->y0 ? bounds.y0 : clip->y0;
        int iy1 = bounds.y1 < clip->y1 ? bounds.y1 : clip->y1;

        size_t row_words = buffer_row_words(b);
        int cached_k = 0;
        float bound0 = 0.0f;
        float bound1 = 0.0f;
        bool have_bounds = false;
        bool have_organic = false;
        float org0 = 0.0f;
        float org1 = 0.0f;
        int run_k = -9999;
        int run_a = 0;
        int run_b = 0;
        bool run_valid = false;
        for (int px = ix0; px < ix1; px++) {
            float lx = ((float)px + 0.5f) / scale_x;
            /* Organic overhang and bin rounding must never paint snow in the
             * empty space beside a window, bar or other covered segment. */
            if (!snow_pile_spans_x(pile, lx))
                continue;
            float u = (lx - pile->x) / PILE_BIN;
            float fl = floorf(u);
            int k = (int)fl;
            float frac = u - fl;
            float h = 0.0f;
            float base_y = py_base;
            if (!organic) {
                if (!have_bounds || k != cached_k) {
                    if (have_bounds && k == cached_k + 1) {
                        bound0 = bound1;
                        bound1 = pile_boundary_height(pile, k + 1);
                    } else {
                        bound0 = pile_boundary_height(pile, k);
                        bound1 = pile_boundary_height(pile, k + 1);
                    }
                    cached_k = k;
                    have_bounds = true;
                }
                h = bound0 + (bound1 - bound0) * frac;
            } else {
                bool inside = k >= 0 && k < pile->count && pile->open[k] != 0;
                if (inside) {
                    if (!have_organic || k != cached_k) {
                        if (k == run_k + 1 && run_valid) {
                            run_k = k;
                            if (k > run_b)
                                run_b = k;
                        } else {
                            run_k = k;
                            run_valid = true;
                            run_a = k;
                            while (run_a > 0 && pile->open[run_a - 1])
                                run_a--;
                            run_b = k;
                            while (run_b + 1 < pile->count && pile->open[run_b + 1])
                                run_b++;
                        }
                        org0 = pile_organic_height(pile, k, 0.0f);
                        org1 = pile_organic_height(pile, k, 1.0f);
                        cached_k = k;
                        have_organic = true;
                        have_bounds = true;
                    }
                    h = org0 + (org1 - org0) * frac;
                    if (irregularity > 0.0f && h > 0.001f) {
                        float n = pile_noise(lx * 0.055f + pile->x * 0.017f,
                                             pile->key * 17 + 3) +
                                  0.4f * pile_noise(lx * 0.14f, pile->key * 29 + 11);
                        float amp = irregularity * 2.0f;
                        if (h < 2.0f)
                            amp *= h * 0.5f;
                        h += amp * n;
                        if (h < 0.0f)
                            h = 0.0f;
                    }
                    if (wind_amt > 0.0f && crest > 0.0f && h > 0.001f) {
                        float start_x = pile->x + (float)run_a * PILE_BIN;
                        float end_x = pile->x + (float)(run_b + 1) * PILE_BIN;
                        float run_len = end_x - start_x;
                        float span = run_len * 0.5f;
                        if (span > 80.0f)
                            span = 80.0f;
                        if (span < 6.0f)
                            span = 6.0f;
                        float dist = wind >= 0.0f ? lx - start_x : end_x - lx;
                        float influence = 1.0f - dist / span;
                        if (influence > 0.0f) {
                            if (influence > 1.0f)
                                influence = 1.0f;
                            float boost = h * crest * wind_amt * 0.34f * influence;
                            if (boost > 6.0f)
                                boost = 6.0f;
                            h += boost;
                        }
                    }
                } else if (overhang_r > 0.01f && overhang_bins > 0) {
                    float edge_h = 0.0f;
                    float best_dx = 1e9f;
                    for (int step = 1; step <= overhang_bins; step++) {
                        int j = k - step;
                        if (j < 0)
                            break;
                        if (j >= pile->count || !pile->open[j])
                            continue;
                        float hh = pile_smoothed_height(pile, j);
                        if (hh > 0.05f) {
                            float bx = pile->x + (float)(j + 1) * PILE_BIN;
                            float dx = lx - bx;
                            if (dx >= -0.05f && dx < best_dx) {
                                best_dx = dx;
                                edge_h = hh;
                            }
                        }
                        break;
                    }
                    for (int step = 1; step <= overhang_bins; step++) {
                        int j = k + step - 1;
                        if (j < 0)
                            continue;
                        if (j >= pile->count)
                            break;
                        if (!pile->open[j])
                            continue;
                        float hh = pile_smoothed_height(pile, j);
                        if (hh > 0.05f) {
                            float bx = pile->x + (float)j * PILE_BIN;
                            float dx = bx - lx;
                            if (dx >= -0.05f && dx < best_dx) {
                                best_dx = dx;
                                edge_h = hh;
                            }
                        }
                        break;
                    }
                    if (edge_h > 0.05f) {
                        float q = best_dx / overhang_r;
                        if (q < 0.0f)
                            q = 0.0f;
                        if (q < 1.0f) {
                            float cap = sqrtf(fmaxf(0.0f, 1.0f - q * q));
                            h = edge_h * cap;
                            float droop = overhang * 3.2f * (1.0f - q);
                            base_y = py_base + droop * scale_y;
                        }
                    }
                }
            }
            if (h <= 0.001f)
                continue;
            float surface = py_ledge - h * scale_y;
            int ystart = (int)floorf(surface - feather * 0.5f);
            if (ystart < iy0)
                ystart = iy0;
            int yend = (int)ceilf(base_y);
            if (yend > iy1)
                yend = iy1;
            for (int py = ystart; py < yend; py++) {
                float yc = (float)py + 0.5f;
                float d = yc - surface;
                float cover = (d + feather * 0.5f) / feather;
                if (cover <= 0.0f)
                    continue;
                if (cover > 1.0f)
                    cover = 1.0f;
                float bc = base_y - (float)py;
                if (bc <= 0.0f)
                    continue;
                if (bc < 1.0f)
                    cover *= bc;
                float shade = (d - feather * 0.5f) / shade_depth;
                if (shade < 0.0f)
                    shade = 0.0f;
                else if (shade > 1.0f)
                    shade = 1.0f;
                float alpha = cover * base_opacity;
                uint32_t a = fast_round_u32(alpha * 255.0f);
                if (a == 0)
                    continue;
                if (a > 255)
                    a = 255;
                float r = light_r + (shadow_r - light_r) * shade;
                float g = light_g + (shadow_g - light_g) * shade;
                float bv = light_b + (shadow_b - light_b) * shade;
                uint32_t sr = fast_round_u32(r * alpha);
                uint32_t sg = fast_round_u32(g * alpha);
                uint32_t sb = fast_round_u32(bv * alpha);
                pile_blend_pixel(&b->pixels[(size_t)py * row_words + (size_t)px], a, sr, sg, sb);
            }
        }
    }
}
