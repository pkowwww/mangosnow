#include "mangosnow.h"
#include "render_internal.h"

#include <math.h>
#include <string.h>
#include <wayland-client.h>

/* ---------- Cosmetic particle rendering ---------- */

static void fx_render_pos(const Output *o, const FxParticle *p, float *x, float *y)
{
    float a = o->render_alpha;
    if (a < 0.0f)
        a = 0.0f;
    else if (a > 1.0f)
        a = 1.0f;
    *x = p->prev_x + (p->x - p->prev_x) * a;
    *y = p->prev_y + (p->y - p->prev_y) * a;
}

Rect fx_particle_box(const Output *o, const FxParticle *p)
{
    float sx = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float sy = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float lx;
    float ly;
    fx_render_pos(o, p, &lx, &ly);
    float cx = lx * sx;
    float cy = ly * sy;
    float ex;
    float ey;
    if (p->kind == FX_STREAM) {
        ex = (p->length * 0.5f + p->radius + 3.0f) * sx;
        ey = (p->radius + 3.5f) * sy;
    } else if (p->kind == FX_SPARKLE) {
        float r = p->radius * 3.2f + 2.0f;
        ex = r * sx;
        ey = r * sy;
    } else {
        float r = p->radius + 2.5f;
        ex = r * sx;
        ey = r * sy;
    }
    int x0 = (int)floorf(cx - ex) - 1;
    int y0 = (int)floorf(cy - ey) - 1;
    int x1 = (int)ceilf(cx + ex) + 1;
    int y1 = (int)ceilf(cy + ey) + 1;
    return (Rect){x0, y0, x1, y1};
}

static inline void fx_blend(uint32_t *dst, const TintLut *lut, uint32_t sa)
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

static float fx_envelope(float age, float life)
{
    if (life <= 0.0f)
        return 0.0f;
    float t = age / life;
    if (t <= 0.0f || t >= 1.0f)
        return 0.0f;
    float fade_in = t < 0.16f ? t / 0.16f : 1.0f;
    float fade_out = (1.0f - t) / 0.84f;
    if (fade_out > 1.0f)
        fade_out = 1.0f;
    float e = fade_in < fade_out ? fade_in : fade_out;
    return e * e;
}

static void draw_soft_circle(Buffer *b, const Rect *clip, const Rect *box,
                             const TintLut *lut, float cx, float cy, float radius,
                             float alpha)
{
    if (radius <= 0.05f || alpha <= 0.001f)
        return;
    int x0 = box->x0 > clip->x0 ? box->x0 : clip->x0;
    int y0 = box->y0 > clip->y0 ? box->y0 : clip->y0;
    int x1 = box->x1 < clip->x1 ? box->x1 : clip->x1;
    int y1 = box->y1 < clip->y1 ? box->y1 : clip->y1;
    if (x0 >= x1 || y0 >= y1)
        return;
    float inv_r = 1.0f / radius;
    size_t row_words = buffer_row_words(b);
    for (int y = y0; y < y1; y++) {
        float dy = ((float)y + 0.5f - cy) * inv_r;
        uint32_t *drow = b->pixels + (size_t)y * row_words;
        for (int x = x0; x < x1; x++) {
            float dx = ((float)x + 0.5f - cx) * inv_r;
            float d2 = dx * dx + dy * dy;
            if (d2 >= 1.0f)
                continue;
            float cov = 1.0f - sqrtf(d2);
            cov *= cov;
            uint32_t sa = fast_round_u32(cov * alpha * 255.0f);
            if (sa > 255u)
                sa = 255u;
            fx_blend(&drow[x], lut, sa);
        }
    }
}

static void draw_sparkle(Buffer *b, const Rect *clip, const Rect *box, const FxParticle *p,
                         float cx, float cy, float scale)
{
    float t = p->age / p->life;
    if (t <= 0.0f || t >= 1.0f)
        return;
    float env = sinf(3.14159265f * t);
    env *= env;
    float speed = p->drag > 0.05f ? p->drag : 1.0f;
    float tw = sinf(p->age * 6.5f * speed + p->phase);
    tw = 0.5f + 0.5f * tw;
    tw = 0.25f + 0.75f * tw * tw;
    float alpha = p->alpha * env * tw;
    if (alpha <= 0.002f)
        return;

    const TintLut *lut = p->tint ? &tint_accent : &tint_highlight;
    float len = p->radius * 2.3f * scale;
    if (len < 1.6f)
        len = 1.6f;
    float thick = p->radius * 0.34f * scale;
    if (thick < 0.55f)
        thick = 0.55f;
    float core = p->radius * 0.72f * scale;
    if (core < 0.75f)
        core = 0.75f;

    int x0 = box->x0 > clip->x0 ? box->x0 : clip->x0;
    int y0 = box->y0 > clip->y0 ? box->y0 : clip->y0;
    int x1 = box->x1 < clip->x1 ? box->x1 : clip->x1;
    int y1 = box->y1 < clip->y1 ? box->y1 : clip->y1;
    if (x0 >= x1 || y0 >= y1)
        return;
    size_t row_words = buffer_row_words(b);
    float inv_len = 1.0f / len;
    float inv_thick = 1.0f / thick;
    float inv_core = 1.0f / core;
    for (int y = y0; y < y1; y++) {
        float dy = (float)y + 0.5f - cy;
        float ay = fabsf(dy);
        uint32_t *drow = b->pixels + (size_t)y * row_words;
        for (int x = x0; x < x1; x++) {
            float dx = (float)x + 0.5f - cx;
            float ax = fabsf(dx);
            float arm_h = 0.0f;
            float arm_v = 0.0f;
            if (ax < len && ay < thick) {
                arm_h = (1.0f - ax * inv_len) * (1.0f - ay * inv_thick);
            }
            if (ay < len && ax < thick) {
                arm_v = (1.0f - ay * inv_len) * (1.0f - ax * inv_thick);
            }
            float cov = arm_h > arm_v ? arm_h : arm_v;
            float d = sqrtf(dx * dx + dy * dy);
            if (d < core) {
                float c = 1.0f - d * inv_core;
                if (c > cov)
                    cov = c;
            }
            if (cov <= 0.0f)
                continue;
            uint32_t sa = fast_round_u32(cov * alpha * 255.0f);
            if (sa > 255u)
                sa = 255u;
            fx_blend(&drow[x], lut, sa);
        }
    }
}

static void draw_stream(Buffer *b, const Rect *clip, const Rect *box, const FxParticle *p,
                        float cx, float cy, float sx, float sy)
{
    float alpha = p->alpha * fx_envelope(p->age, p->life);
    if (alpha <= 0.002f)
        return;
    float half_len = p->length * 0.5f * sx;
    float thick = p->radius * sy;
    if (half_len < 2.0f)
        half_len = 2.0f;
    if (thick < 0.7f)
        thick = 0.7f;
    float wobble = sinf(p->age * 3.2f + p->phase) * 0.45f * sy;
    cy += wobble;
    int x0 = box->x0 > clip->x0 ? box->x0 : clip->x0;
    int y0 = box->y0 > clip->y0 ? box->y0 : clip->y0;
    int x1 = box->x1 < clip->x1 ? box->x1 : clip->x1;
    int y1 = box->y1 < clip->y1 ? box->y1 : clip->y1;
    if (x0 >= x1 || y0 >= y1)
        return;
    size_t row_words = buffer_row_words(b);
    float inv_len = 1.0f / half_len;
    float inv_thick = 1.0f / thick;
    for (int y = y0; y < y1; y++) {
        float dy = fabsf((float)y + 0.5f - cy) * inv_thick;
        if (dy >= 1.0f)
            continue;
        float across = 1.0f - dy;
        across = across * across * (3.0f - 2.0f * across);
        uint32_t *drow = b->pixels + (size_t)y * row_words;
        for (int x = x0; x < x1; x++) {
            float dx = fabsf((float)x + 0.5f - cx) * inv_len;
            if (dx >= 1.0f)
                continue;
            float along = 1.0f - dx;
            along = along * along * (3.0f - 2.0f * along);
            float cov = along * across;
            if (cov <= 0.001f)
                continue;
            uint32_t sa = fast_round_u32(cov * alpha * 255.0f);
            if (sa > 255u)
                sa = 255u;
            fx_blend(&drow[x], &tint_stream, sa);
        }
    }
}

void draw_fx_region(const Output *o, Buffer *b, const Rect *clip)
{
    const SnowScene *scene = &o->snow;
    if (scene->fx_count <= 0)
        return;
    float sx = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float sy = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    int base = scene->count + MAX_DEBRIS;
    for (int i = 0; i < scene->fx_count; i++) {
        const FxParticle *p = &scene->fx[i];
        if (!p->active)
            continue;
        const Rect *box = &o->cur_boxes[base + i];
        if (box->x1 <= clip->x0 || box->x0 >= clip->x1 ||
            box->y1 <= clip->y0 || box->y0 >= clip->y1)
            continue;
        float lx;
        float ly;
        fx_render_pos(o, p, &lx, &ly);
        float cx = lx * sx;
        float cy = ly * sy;
        if (p->kind == FX_SPARKLE) {
            draw_sparkle(b, clip, box, p, cx, cy, (sx + sy) * 0.5f);
        } else if (p->kind == FX_STREAM) {
            draw_stream(b, clip, box, p, cx, cy, sx, sy);
        } else {
            float env = fx_envelope(p->age, p->life);
            float alpha = p->alpha * env;
            if (p->kind == FX_PUFF) {
                const TintLut *lut = p->tint ? &tint_accent : &tint_pile_light;
                draw_soft_circle(b, clip, box, lut, cx, cy,
                                 p->radius * (sx + sy) * 0.5f, alpha);
            } else {
                const TintLut *lut = p->tint ? &tint_accent : &tint_flake;
                draw_soft_circle(b, clip, box, lut, cx, cy,
                                 p->radius * (sx + sy) * 0.5f, alpha);
            }
        }
    }
}
