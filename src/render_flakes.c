#include "mangosnow.h"
#include "render_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

/* ---------- Flake sprites ---------- */

void flake_render_pos(const Output *o, const Flake *f, float *x, float *y)
{
    float a = o->render_alpha;
    if (a < 0.0f)
        a = 0.0f;
    else if (a > 1.0f)
        a = 1.0f;
    *x = f->prev_x + (f->x - f->prev_x) * a;
    *y = f->prev_y + (f->y - f->prev_y) * a;
}

bool flake_rotates(const Config *cfg, const Flake *f)
{
    if (!cfg->life.enabled || !cfg->life.wobble)
        return false;
    if (f->debris || f->landed)
        return false;
    if (f->shape >= SHAPE_CRYSTAL0 && f->shape <= SHAPE_CRYSTAL2)
        return true;
    return f->shape == SHAPE_LEAF || f->shape == SHAPE_PETAL;
}

float flake_spin_angle(const Output *o, const Flake *f)
{
    const Config *cfg = &o->app->cfg;
    if (!flake_rotates(cfg, f))
        return 0.0f;
    float wob = cfg->life.wobble_intensity;
    if (wob <= 0.0f)
        return 0.0f;
    if (wob > 2.5f)
        wob = 2.5f;
    return f->spin_phase + (float)o->sim_time * f->spin_rate * (0.35f + 0.65f * wob);
}

static inline uint32_t sprite_sample(const uint8_t *alpha_map, int size, int x, int y)
{
    if ((unsigned)x >= (unsigned)size || (unsigned)y >= (unsigned)size)
        return 0u;
    return alpha_map[(size_t)y * (size_t)size + (size_t)x];
}

static inline void blend_flake_pixel(uint32_t *dst, const TintLut *lut, uint32_t sa)
{
    if (!sa)
        return;
    uint32_t out = *dst;
    if (out == 0) {
        *dst = lut->premult[sa];
        return;
    }
    uint32_t inv = inv_alpha[sa];
    uint32_t dr = (out >> 16) & 0xffu;
    uint32_t dg = (out >> 8) & 0xffu;
    uint32_t db = out & 0xffu;
    uint32_t da = (out >> 24) & 0xffu;
    uint32_t r = lut->r[sa] + (dr * inv + 127u) / 255u;
    uint32_t g = lut->g[sa] + (dg * inv + 127u) / 255u;
    uint32_t bv = lut->b[sa] + (db * inv + 127u) / 255u;
    uint32_t a = sa + (da * inv + 127u) / 255u;
    *dst = (a << 24) | (r << 16) | (g << 8) | bv;
}

static void draw_flake_rotated(const Output *o, Buffer *b, const Flake *f, const Sprite *sp,
                               const TintLut *lut, int alpha, float cx, float cy,
                               const Rect *box, const Rect *clip)
{
    (void)o;
    int x0 = box->x0 > clip->x0 ? box->x0 : clip->x0;
    int y0 = box->y0 > clip->y0 ? box->y0 : clip->y0;
    int x1 = box->x1 < clip->x1 ? box->x1 : clip->x1;
    int y1 = box->y1 < clip->y1 ? box->y1 : clip->y1;
    if (x0 >= x1 || y0 >= y1)
        return;

    float angle = flake_spin_angle(o, f);
    float c = cosf(angle);
    float s = sinf(angle);
    int size = sp->size;
    float half = (float)size * 0.5f;
    const uint8_t *alpha_map = sp->alpha;
    size_t row_words = buffer_row_words(b);

    for (int y = y0; y < y1; y++) {
        float dy = (float)y + 0.5f - cy;
        uint32_t *drow = b->pixels + (size_t)y * row_words;
        for (int x = x0; x < x1; x++) {
            float dx = (float)x + 0.5f - cx;
            float u = dx * c + dy * s + half - 0.5f;
            float v = -dx * s + dy * c + half - 0.5f;
            float uf = floorf(u);
            float vf = floorf(v);
            int ix = (int)uf;
            int iy = (int)vf;
            float fx = u - uf;
            float fy = v - vf;
            if (fx < 0.0f)
                fx = 0.0f;
            if (fy < 0.0f)
                fy = 0.0f;
            uint32_t wx = fast_round_u32(fx * 256.0f);
            uint32_t wy = fast_round_u32(fy * 256.0f);
            if (wx > 256u)
                wx = 256u;
            if (wy > 256u)
                wy = 256u;
            uint32_t wx0 = 256u - wx;
            uint32_t wy0 = 256u - wy;

            uint32_t m00 = sprite_sample(alpha_map, size, ix, iy);
            uint32_t m10 = sprite_sample(alpha_map, size, ix + 1, iy);
            uint32_t m01 = sprite_sample(alpha_map, size, ix, iy + 1);
            uint32_t m11 = sprite_sample(alpha_map, size, ix + 1, iy + 1);
            if ((m00 | m10 | m01 | m11) == 0u)
                continue;
            uint32_t top_row = m00 * wx0 + m10 * wx;
            uint32_t bot_row = m01 * wx0 + m11 * wx;
            uint32_t m = (top_row * wy0 + bot_row * wy + 32768u) >> 16;
            if (!m)
                continue;
            uint32_t sa = (m * (uint32_t)alpha + 127u) / 255u;
            blend_flake_pixel(&drow[x], lut, sa);
        }
    }
}

void draw_flake_cached(const Output *o, Buffer *b, const Flake *f, int index,
                       const Rect *clip)
{
    const Sprite *sp = o->cur_sprites[index];
    if (!sp)
        return;

    const Rect *box = &o->cur_boxes[index];
    int x0 = box->x0 > clip->x0 ? box->x0 : clip->x0;
    int y0 = box->y0 > clip->y0 ? box->y0 : clip->y0;
    int x1 = box->x1 < clip->x1 ? box->x1 : clip->x1;
    int y1 = box->y1 < clip->y1 ? box->y1 : clip->y1;
    if (x0 >= x1 || y0 >= y1)
        return;

    float twinkle = 1.0f;
    if (!f->debris && f->sway_rate > 0.0f) {
        float phase = (float)o->sim_time * f->sway_rate * 1.7f + f->phase * 3.1f;
        twinkle = 0.88f + 0.12f * sinf(phase);
    }
    int alpha = (int)fast_round_u32(f->alpha * twinkle * 255.0f);
    if (alpha <= 0)
        return;
    if (alpha > 255)
        alpha = 255;

    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float rx;
    float ry;
    flake_render_pos(o, f, &rx, &ry);
    const TintLut *lut = f->color ? &tint_accent : &tint_flake;

    if (flake_rotates(&o->app->cfg, f)) {
        draw_flake_rotated(o, b, f, sp, lut, alpha, rx * scale_x, ry * scale_y, box, clip);
        return;
    }

    int size = sp->size;
    float left = rx * scale_x - (float)size * 0.5f;
    float top = ry * scale_y - (float)size * 0.5f;
    int base_x = (int)floorf(left);
    int base_y = (int)floorf(top);
    float frac_x = left - (float)base_x;
    float frac_y = top - (float)base_y;
    if (frac_x < 0.0f)
        frac_x = 0.0f;
    if (frac_y < 0.0f)
        frac_y = 0.0f;

    int shift_x = frac_x > 0.0f ? -1 : 0;
    int shift_y = frac_y > 0.0f ? -1 : 0;
    float fx = frac_x > 0.0f ? 1.0f - frac_x : 0.0f;
    float fy = frac_y > 0.0f ? 1.0f - frac_y : 0.0f;
    uint32_t wx = fast_round_u32(fx * 256.0f);
    uint32_t wy = fast_round_u32(fy * 256.0f);
    if (wx > 256)
        wx = 256;
    if (wy > 256)
        wy = 256;
    uint32_t wx0 = 256u - wx;
    uint32_t wy0 = 256u - wy;

    int dst_x0 = base_x > x0 ? base_x : x0;
    int dst_y0 = base_y > y0 ? base_y : y0;
    int dst_x1 = base_x + size + 1 < x1 ? base_x + size + 1 : x1;
    int dst_y1 = base_y + size + 1 < y1 ? base_y + size + 1 : y1;
    if (dst_x0 >= dst_x1 || dst_y0 >= dst_y1)
        return;

    size_t row_words = buffer_row_words(b);
    size_t sprite_size = (size_t)size;
    const uint8_t *alpha_map = sp->alpha;
    int lx_start = dst_x0 - base_x + shift_x;
    for (int y = dst_y0; y < dst_y1; y++) {
        int ly0 = y - base_y + shift_y;
        int ly1 = ly0 + 1;
        const uint8_t *row0 =
            (unsigned)ly0 < (unsigned)size ? alpha_map + (size_t)ly0 * sprite_size : NULL;
        const uint8_t *row1 =
            (unsigned)ly1 < (unsigned)size ? alpha_map + (size_t)ly1 * sprite_size : NULL;
        uint32_t *drow = b->pixels + (size_t)y * row_words + (size_t)dst_x0;
        int lx = lx_start;
        for (int x = dst_x0; x < dst_x1; x++, lx++) {
            uint32_t m00 = 0;
            uint32_t m10 = 0;
            uint32_t m01 = 0;
            uint32_t m11 = 0;
            if ((unsigned)lx < (unsigned)size) {
                if (row0)
                    m00 = row0[lx];
                if (row1)
                    m01 = row1[lx];
            }
            int lx1 = lx + 1;
            if ((unsigned)lx1 < (unsigned)size) {
                if (row0)
                    m10 = row0[lx1];
                if (row1)
                    m11 = row1[lx1];
            }
            uint32_t top_row = m00 * wx0 + m10 * wx;
            uint32_t bot_row = m01 * wx0 + m11 * wx;
            uint32_t m = (top_row * wy0 + bot_row * wy + 32768u) >> 16;
            if (!m)
                continue;
            uint32_t sa = (m * (uint32_t)alpha + 127u) / 255u;
            blend_flake_pixel(&drow[x - dst_x0], lut, sa);
        }
    }
}
