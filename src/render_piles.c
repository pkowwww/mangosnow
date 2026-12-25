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

static float pile_boundary_height(const Pile *pile, int k)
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
    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float feather = PILE_FEATHER * scale_y;
    float shade_depth = PILE_SHADE_DEPTH * scale_y;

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
        bounds.x0 = (int)floorf(px0) - 1;
        bounds.y0 = (int)floorf(py_top);
        bounds.x1 = (int)ceilf(px1) + 1;
        bounds.y1 = (int)ceilf(py_base) + 1;
        if (bounds.x1 <= clip->x0 || bounds.x0 >= clip->x1 || bounds.y1 <= clip->y0 ||
            bounds.y0 >= clip->y1)
            continue;

        int ix0 = bounds.x0 > clip->x0 ? bounds.x0 : clip->x0;
        int ix1 = bounds.x1 < clip->x1 ? bounds.x1 : clip->x1;
        int iy0 = bounds.y0 > clip->y0 ? bounds.y0 : clip->y0;
        int iy1 = bounds.y1 < clip->y1 ? bounds.y1 : clip->y1;

        size_t row_words = (size_t)b->width;
        int cached_k = 0;
        float bound0 = 0.0f;
        float bound1 = 0.0f;
        bool have_bounds = false;
        for (int px = ix0; px < ix1; px++) {
            float lx = ((float)px + 0.5f) / scale_x;
            float u = (lx - pile->x) * 0.25f;
            float fl = floorf(u);
            int k = (int)fl;
            float frac = u - fl;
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
            float h = bound0 + (bound1 - bound0) * frac;
            if (h <= 0.001f)
                continue;
            float surface = py_ledge - h * scale_y;
            int ystart = (int)floorf(surface - feather * 0.5f);
            if (ystart < iy0)
                ystart = iy0;
            int yend = (int)ceilf(py_base);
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
                float bc = py_base - (float)py;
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
                uint32_t a = (uint32_t)lroundf(alpha * 255.0f);
                if (a == 0)
                    continue;
                if (a > 255)
                    a = 255;
                float r = 250.0f + (198.0f - 250.0f) * shade;
                float g = 247.0f + (191.0f - 247.0f) * shade;
                float bv = 242.0f + (182.0f - 242.0f) * shade;
                uint32_t sr = (uint32_t)lroundf(r * alpha);
                uint32_t sg = (uint32_t)lroundf(g * alpha);
                uint32_t sb = (uint32_t)lroundf(bv * alpha);
                pile_blend_pixel(&b->pixels[(size_t)py * row_words + (size_t)px], a, sr, sg, sb);
            }
        }
    }
}

