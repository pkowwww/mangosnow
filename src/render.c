#include "mangosnow.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

#define SNOW_R 244u
#define SNOW_G 249u
#define SNOW_B 255u

#define PILE_FEATHER 1.6f
#define PILE_SHADE_DEPTH 14.0f
#define PILE_OPACITY 0.96f
#define PILE_DAMAGE_EPS 0.15f

/* Merge nearby damage boxes while the extra overdraw stays below this area.
 * This keeps the number of damage rects sent to the compositor low without
 * forcing mangosnow to repaint large parts of the screen every frame. */
#define DAMAGE_MERGE_AREA 1000LL

/* wlroots collapses more than 20 damage rectangles to their bounding box.
 * With many moving flakes that box is almost the whole screen anyway, so
 * sending the full damage once avoids making the compositor merge hundreds
 * of tiny rects every frame. Small damage sets still go through directly. */
#define DAMAGE_DIRECT_MAX 8

static uint32_t tint_premult[256];
static uint8_t tint_r[256];
static uint8_t tint_g[256];
static uint8_t tint_b[256];
static uint8_t inv_alpha[256];

void render_init(void)
{
    for (uint32_t a = 0; a < 256; a++) {
        uint32_t sr = (a * SNOW_R + 127u) / 255u;
        uint32_t sg = (a * SNOW_G + 127u) / 255u;
        uint32_t sb = (a * SNOW_B + 127u) / 255u;
        tint_premult[a] = (a << 24) | (sr << 16) | (sg << 8) | sb;
        tint_r[a] = (uint8_t)sr;
        tint_g[a] = (uint8_t)sg;
        tint_b[a] = (uint8_t)sb;
        inv_alpha[a] = (uint8_t)(255u - a);
    }
}

uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static bool clip_rect(const Output *o, Rect *r)
{
    if (r->x0 < 0)
        r->x0 = 0;
    if (r->y0 < 0)
        r->y0 = 0;
    if (r->x1 > o->buf_w)
        r->x1 = o->buf_w;
    if (r->y1 > o->buf_h)
        r->y1 = o->buf_h;
    return r->x0 < r->x1 && r->y0 < r->y1;
}

static void rect_union(Rect *dst, const Rect *src)
{
    if (src->x0 < dst->x0)
        dst->x0 = src->x0;
    if (src->y0 < dst->y0)
        dst->y0 = src->y0;
    if (src->x1 > dst->x1)
        dst->x1 = src->x1;
    if (src->y1 > dst->y1)
        dst->y1 = src->y1;
}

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

static float pile_surface_height(const Pile *pile, float local_x)
{
    float u = (local_x - pile->x) / 4.0f;
    float fl = floorf(u);
    int k = (int)fl;
    float frac = u - fl;
    float b0 = pile_boundary_height(pile, k);
    float b1 = pile_boundary_height(pile, k + 1);
    return b0 + (b1 - b0) * frac;
}

static void pile_blend_pixel(uint32_t *dst, uint32_t a, uint32_t sr, uint32_t sg, uint32_t sb)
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

static void draw_piles_region(const Output *o, Buffer *b, const Rect *clip)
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
        for (int px = ix0; px < ix1; px++) {
            float lx = ((float)px + 0.5f) / scale_x;
            float h = pile_surface_height(pile, lx);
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
                float r = 244.0f + (190.0f - 244.0f) * shade;
                float g = 249.0f + (214.0f - 249.0f) * shade;
                float bv = 255.0f + (247.0f - 255.0f) * shade;
                uint32_t sr = (uint32_t)lroundf(r * alpha);
                uint32_t sg = (uint32_t)lroundf(g * alpha);
                uint32_t sb = (uint32_t)lroundf(bv * alpha);
                pile_blend_pixel(&b->pixels[(size_t)py * row_words + (size_t)px], a, sr, sg, sb);
            }
        }
    }
}

/* ---------- Snowballs and snowmen ---------- */

static int render_ball_root(const SnowScene *scene, int index)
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

static int render_ball_depth(const SnowScene *scene, int index)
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

static int render_ball_stack_size(const SnowScene *scene, int root)
{
    int cur = root;
    int size = 1;
    for (int n = 0; n < MAX_SNOWBALL_STACK; n++) {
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
        size++;
    }
    return size;
}

static float circle_cover_norm(float dx, float dy, float cx, float cy, float r, float px)
{
    float ex = dx - cx;
    float ey = dy - cy;
    float d = sqrtf(ex * ex + ey * ey);
    float cov = (r - d) / px + 0.5f;
    if (cov < 0.0f)
        cov = 0.0f;
    else if (cov > 1.0f)
        cov = 1.0f;
    return cov;
}

static float rect_cover_norm(float dx, float dy, float x0, float y0, float x1, float y1,
                             float px)
{
    float cx = fminf(dx - x0, x1 - dx) / px + 0.5f;
    float cy = fminf(dy - y0, y1 - dy) / px + 0.5f;
    float cov = cx < cy ? cx : cy;
    if (cov < 0.0f)
        cov = 0.0f;
    else if (cov > 1.0f)
        cov = 1.0f;
    return cov;
}

static float segment_cover_norm(float dx, float dy, float x0, float y0, float x1, float y1,
                                float half_width, float px)
{
    float vx = x1 - x0;
    float vy = y1 - y0;
    float wx = dx - x0;
    float wy = dy - y0;
    float len2 = vx * vx + vy * vy;
    float t = len2 > 1e-8f ? (wx * vx + wy * vy) / len2 : 0.0f;
    if (t < 0.0f)
        t = 0.0f;
    else if (t > 1.0f)
        t = 1.0f;
    float ex = wx - vx * t;
    float ey = wy - vy * t;
    float d = sqrtf(ex * ex + ey * ey);
    float cov = (half_width - d) / px + 0.5f;
    if (cov < 0.0f)
        cov = 0.0f;
    else if (cov > 1.0f)
        cov = 1.0f;
    return cov;
}

static void ball_overlay_color(float *pr, float *pg, float *pb, float *pa,
                               float r, float g, float b, float cover)
{
    if (cover <= 0.0f)
        return;
    if (cover > 1.0f)
        cover = 1.0f;
    float inv = 1.0f - cover;
    *pr = r * cover + *pr * inv;
    *pg = g * cover + *pg * inv;
    *pb = b * cover + *pb * inv;
    *pa = cover + *pa * inv;
}

static void draw_balls_region(const Output *o, Buffer *b, const Rect *clip)
{
    const SnowScene *scene = &o->snow;
    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float alpha_t = o->render_alpha;
    if (alpha_t < 0.0f)
        alpha_t = 0.0f;
    else if (alpha_t > 1.0f)
        alpha_t = 1.0f;
    size_t row_words = (size_t)b->width;

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        const Snowball *ball = &scene->balls[i];
        if (!ball->active)
            continue;
        float lx = ball->prev_x + (ball->x - ball->prev_x) * alpha_t;
        float ly = ball->prev_y + (ball->y - ball->prev_y) * alpha_t;
        float lr = ball->prev_r + (ball->r - ball->prev_r) * alpha_t;
        float angle = ball->prev_angle + (ball->angle - ball->prev_angle) * alpha_t;
        float cx = lx * scale_x;
        float cy = ly * scale_y;
        float radius = lr * (scale_x + scale_y) * 0.5f;
        if (radius < 0.5f)
            continue;

        int root = render_ball_root(scene, i);
        int depth = render_ball_depth(scene, i);
        int stack = render_ball_stack_size(scene, root);
        bool complete = stack >= MAX_SNOWBALL_STACK;

        float extent = radius * BALL_DAMAGE_PAD + 2.0f;
        int bx0 = (int)floorf(cx - extent);
        int by0 = (int)floorf(cy - extent);
        int bx1 = (int)ceilf(cx + extent);
        int by1 = (int)ceilf(cy + extent);
        int x0 = bx0 > clip->x0 ? bx0 : clip->x0;
        int y0 = by0 > clip->y0 ? by0 : clip->y0;
        int x1 = bx1 < clip->x1 ? bx1 : clip->x1;
        int y1 = by1 < clip->y1 ? by1 : clip->y1;
        if (x0 >= x1 || y0 >= y1)
            continue;

        float px = 1.0f / radius;
        float ca = cosf(angle);
        float sa = sinf(angle);
        static const float spots[3][3] = {
            { -0.36f, 0.08f, 0.11f },
            { 0.30f, -0.26f, 0.085f },
            { 0.26f, 0.36f, 0.08f },
        };

        float edge = 1.0f + 0.6f / radius;
        float edge2 = edge * edge;
        for (int py = y0; py < y1; py++) {
            float dy = ((float)py + 0.5f - cy) / radius;
            uint32_t *row = b->pixels + (size_t)py * row_words;
            for (int px_i = x0; px_i < x1; px_i++) {
                float dx = ((float)px_i + 0.5f - cx) / radius;
                float d2 = dx * dx + dy * dy;
                float pr = 0.0f, pg = 0.0f, pb = 0.0f, pa = 0.0f;

                if (d2 <= edge2) {
                    float d = sqrtf(d2);
                    float cover = (1.0f - d) * radius + 0.5f;
                    if (cover < 0.0f)
                        cover = 0.0f;
                    else if (cover > 1.0f)
                        cover = 1.0f;
                    if (cover > 0.0f) {
                        float z = d2 < 1.0f ? sqrtf(1.0f - d2) : 0.0f;
                        float lit = dx * -0.42f + dy * -0.55f + z * 0.72f;
                        if (lit < 0.0f)
                            lit = 0.0f;
                        else if (lit > 1.0f)
                            lit = 1.0f;
                        float shade = 0.24f + 0.76f * lit;
                        float sr = 170.0f + (246.0f - 170.0f) * shade;
                        float sg = 190.0f + (250.0f - 190.0f) * shade;
                        float sb = 216.0f + (255.0f - 216.0f) * shade;

                        if (!complete) {
                            float rx = dx * ca + dy * sa;
                            float ry = -dx * sa + dy * ca;
                            float spot_cover = 0.0f;
                            for (int s = 0; s < 3; s++) {
                                float cov = circle_cover_norm(rx, ry, spots[s][0],
                                                              spots[s][1], spots[s][2],
                                                              px);
                                if (cov > spot_cover)
                                    spot_cover = cov;
                            }
                            if (spot_cover > 0.0f) {
                                float mix = spot_cover * 0.50f;
                                sr = sr * (1.0f - mix) + 108.0f * mix;
                                sg = sg * (1.0f - mix) + 126.0f * mix;
                                sb = sb * (1.0f - mix) + 152.0f * mix;
                            }
                        }
                        pr = sr * cover;
                        pg = sg * cover;
                        pb = sb * cover;
                        pa = cover;
                    }
                }

                if (complete) {
                    if (depth == 0) {
                        for (int k = 0; k < 3; k++) {
                            float by = -0.34f + (float)k * 0.32f;
                            float cov = circle_cover_norm(dx, dy, 0.0f, by, 0.085f, px);
                            ball_overlay_color(&pr, &pg, &pb, &pa, 42.0f, 46.0f, 58.0f,
                                               cov);
                        }
                    } else if (depth == 1) {
                        float arm_l = segment_cover_norm(dx, dy, -0.72f, -0.05f,
                                                         -1.55f, -0.42f, 0.06f, px);
                        float arm_r = segment_cover_norm(dx, dy, 0.72f, -0.05f,
                                                         1.55f, -0.42f, 0.06f, px);
                        ball_overlay_color(&pr, &pg, &pb, &pa, 96.0f, 68.0f, 46.0f,
                                           arm_l > arm_r ? arm_l : arm_r);
                        for (int k = 0; k < 3; k++) {
                            float by = -0.26f + (float)k * 0.30f;
                            float cov = circle_cover_norm(dx, dy, 0.0f, by, 0.085f, px);
                            ball_overlay_color(&pr, &pg, &pb, &pa, 42.0f, 46.0f, 58.0f,
                                               cov);
                        }
                    } else if (depth == 2) {
                        float crown = rect_cover_norm(dx, dy, -0.31f, -1.38f,
                                                      0.31f, -0.80f, px);
                        ball_overlay_color(&pr, &pg, &pb, &pa, 40.0f, 44.0f, 56.0f,
                                           crown);
                        float band = rect_cover_norm(dx, dy, -0.32f, -0.98f,
                                                     0.32f, -0.86f, px);
                        ball_overlay_color(&pr, &pg, &pb, &pa, 190.0f, 54.0f, 58.0f,
                                           band);
                        float brim = rect_cover_norm(dx, dy, -0.56f, -0.86f,
                                                     0.56f, -0.72f, px);
                        ball_overlay_color(&pr, &pg, &pb, &pa, 40.0f, 44.0f, 56.0f,
                                           brim);
                        float eye_l = circle_cover_norm(dx, dy, -0.28f, -0.08f, 0.085f, px);
                        float eye_r = circle_cover_norm(dx, dy, 0.28f, -0.08f, 0.085f, px);
                        ball_overlay_color(&pr, &pg, &pb, &pa, 34.0f, 38.0f, 48.0f,
                                           eye_l > eye_r ? eye_l : eye_r);
                        float nose = segment_cover_norm(dx, dy, 0.02f, 0.10f,
                                                        0.56f, 0.20f, 0.065f, px);
                        ball_overlay_color(&pr, &pg, &pb, &pa, 244.0f, 148.0f, 50.0f,
                                           nose);
                    }
                }

                if (pa <= 0.0f)
                    continue;
                uint32_t a8 = (uint32_t)lroundf(pa * 255.0f);
                if (a8 == 0)
                    continue;
                if (a8 > 255)
                    a8 = 255;
                uint32_t sr8 = (uint32_t)lroundf(pr);
                uint32_t sg8 = (uint32_t)lroundf(pg);
                uint32_t sb8 = (uint32_t)lroundf(pb);
                if (sr8 > a8)
                    sr8 = a8;
                if (sg8 > a8)
                    sg8 = a8;
                if (sb8 > a8)
                    sb8 = a8;
                pile_blend_pixel(&row[px_i], a8, sr8, sg8, sb8);
            }
        }
    }
}

/* ---------- Flake sprites ---------- */

static void flake_render_pos(const Output *o, const Flake *f, float *x, float *y)
{
    float a = o->render_alpha;
    if (a < 0.0f)
        a = 0.0f;
    else if (a > 1.0f)
        a = 1.0f;
    *x = f->prev_x + (f->x - f->prev_x) * a;
    *y = f->prev_y + (f->y - f->prev_y) * a;
}

static void draw_flake_cached(const Output *o, Buffer *b, const Flake *f, int index,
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

    int alpha = (int)lroundf(f->alpha * 255.0f);
    if (alpha <= 0)
        return;
    if (alpha > 255)
        alpha = 255;

    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float rx;
    float ry;
    flake_render_pos(o, f, &rx, &ry);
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
    uint32_t wx = (uint32_t)lroundf(fx * 256.0f);
    uint32_t wy = (uint32_t)lroundf(fy * 256.0f);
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

    size_t row_words = (size_t)b->width;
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
            if (!sa)
                continue;
            uint32_t out = drow[x - dst_x0];
            if (out == 0) {
                drow[x - dst_x0] = tint_premult[sa];
                continue;
            }
            uint32_t inv = inv_alpha[sa];
            uint32_t dr = (out >> 16) & 0xffu;
            uint32_t dg = (out >> 8) & 0xffu;
            uint32_t db = out & 0xffu;
            uint32_t da = (out >> 24) & 0xffu;
            uint32_t r = tint_r[sa] + (dr * inv + 127u) / 255u;
            uint32_t g = tint_g[sa] + (dg * inv + 127u) / 255u;
            uint32_t bv = tint_b[sa] + (db * inv + 127u) / 255u;
            uint32_t a = sa + (da * inv + 127u) / 255u;
            drow[x - dst_x0] = (a << 24) | (r << 16) | (g << 8) | bv;
        }
    }
}

static void present_rect(Buffer *b, const Rect *r)
{
    if (!b->dmabuf)
        return;
    int x0 = r->x0 < 0 ? 0 : r->x0;
    int y0 = r->y0 < 0 ? 0 : r->y0;
    int x1 = r->x1 > b->width ? b->width : r->x1;
    int y1 = r->y1 > b->height ? b->height : r->y1;
    if (x0 >= x1 || y0 >= y1)
        return;
    size_t row_bytes = (size_t)(x1 - x0) * 4u;
    size_t offset = (size_t)x0 * 4u;
    const uint8_t *src = (const uint8_t *)b->pixels;
    for (int y = y0; y < y1; y++) {
        memcpy(b->dmabuf + (size_t)y * (size_t)b->dmabuf_stride + offset,
               src + (size_t)y * (size_t)b->stride + offset, row_bytes);
    }
}

static void clear_region(Buffer *b, const Rect *r)
{
    int width = r->x1 - r->x0;
    if (width <= 0)
        return;
    size_t row_words = (size_t)b->width;
    for (int y = r->y0; y < r->y1; y++) {
        uint32_t *row = b->pixels + (size_t)y * row_words + (size_t)r->x0;
        memset(row, 0, (size_t)width * sizeof(uint32_t));
    }
}

static void draw_scene_region(const Output *o, Buffer *b, const Rect *clip)
{
    if (o->app->cfg.count <= 0 || o->fullscreen)
        return;
    draw_piles_region(o, b, clip);
    if (o->app->cfg.snowmen)
        draw_balls_region(o, b, clip);
    const SnowScene *scene = &o->snow;
    for (int i = 0; i < scene->count; i++) {
        const Rect *box = &o->cur_boxes[i];
        if (box->x1 <= clip->x0 || box->x0 >= clip->x1 ||
            box->y1 <= clip->y0 || box->y0 >= clip->y1)
            continue;
        draw_flake_cached(o, b, &scene->flakes[i], i, clip);
    }
    int base = scene->count;
    for (int j = 0; j < scene->debris_count; j++) {
        int index = base + j;
        const Rect *box = &o->cur_boxes[index];
        if (box->x1 <= clip->x0 || box->x0 >= clip->x1 ||
            box->y1 <= clip->y0 || box->y0 >= clip->y1)
            continue;
        draw_flake_cached(o, b, &scene->debris[j], index, clip);
    }
}

static void frame_done(void *data, struct wl_callback *callback, uint32_t time_ms)
{
    (void)time_ms;
    Output *o = data;
    if (o->frame_cb == callback)
        o->frame_cb = NULL;
    o->frame_ready = true;
    wl_callback_destroy(callback);
}

static const struct wl_callback_listener frame_listener = {
    .done = frame_done,
};

static int scene_capacity(const SnowScene *scene)
{
    if (scene->count <= 0)
        return 0;
    return scene->count + MAX_DEBRIS;
}

static void compute_one_box(Output *o, const Flake *f, int index)
{
    SnowScene *scene = &o->snow;
    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float scale = (scale_x + scale_y) * 0.5f;
    (void)scene;
    const Sprite *sp = sprites_pick(&o->app->sprites, f->shape, f->radius, scale);
    o->cur_sprites[index] = sp;
    if (!sp) {
        o->cur_boxes[index] = (Rect){0, 0, 0, 0};
        return;
    }
    float rx;
    float ry;
    flake_render_pos(o, f, &rx, &ry);
    int size = sp->size;
    float left = rx * scale_x - (float)size * 0.5f;
    float top = ry * scale_y - (float)size * 0.5f;
    int x0 = (int)floorf(left);
    int y0 = (int)floorf(top);
    o->cur_boxes[index] = (Rect){x0, y0, x0 + size + 1, y0 + size + 1};
}

static void compute_flake_boxes(Output *o)
{
    SnowScene *scene = &o->snow;
    for (int i = 0; i < scene->count; i++)
        compute_one_box(o, &scene->flakes[i], i);
    int base = scene->count;
    for (int j = 0; j < MAX_DEBRIS; j++) {
        int index = base + j;
        if (j >= scene->debris_count) {
            o->cur_sprites[index] = NULL;
            o->cur_boxes[index] = (Rect){0, 0, 0, 0};
            continue;
        }
        compute_one_box(o, &scene->debris[j], index);
    }
}

static bool render_full(Output *o, Buffer *b)
{
    memset(b->pixels, 0, b->size);
    Rect full = {.x0 = 0, .y0 = 0, .x1 = o->buf_w, .y1 = o->buf_h};
    draw_scene_region(o, b, &full);
    b->full_dirty = false;
    b->pile_rect_count = 0;
    return true;
}

static void buffer_add_pile_rect(Output *o, Buffer *b, Rect r)
{
    if (b->full_dirty)
        return;
    if (!clip_rect(o, &r))
        return;
    for (int i = 0; i < b->pile_rect_count; i++) {
        Rect *e = &b->pile_rects[i];
        if (r.x0 <= e->x1 + 2 && e->x0 <= r.x1 + 2 && r.y0 <= e->y1 + 2 && e->y0 <= r.y1 + 2) {
            rect_union(e, &r);
            return;
        }
    }
    if (b->pile_rect_count >= PILE_DAMAGE_MAX) {
        b->full_dirty = true;
        b->pile_rect_count = 0;
        return;
    }
    b->pile_rects[b->pile_rect_count++] = r;
}

static void add_logical_pile_damage(Output *o, Rect r)
{
    float sx = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float sy = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    Rect phys;
    phys.x0 = (int)floorf((float)r.x0 * sx) - 1;
    phys.y0 = (int)floorf((float)r.y0 * sy) - 1;
    phys.x1 = (int)ceilf((float)r.x1 * sx) + 1;
    phys.y1 = (int)ceilf((float)r.y1 * sy) + 1;
    for (int i = 0; i < o->buffer_count; i++)
        buffer_add_pile_rect(o, &o->buffers[i], phys);
}

static void sync_pile_snapshots(Output *o)
{
    SnowScene *scene = &o->snow;
    for (int i = 0; i < scene->pile_count; i++) {
        Pile *pile = &scene->piles[i];
        if (pile->count > 0 && pile->shown_bins)
            memcpy(pile->shown_bins, pile->bins, (size_t)pile->count * sizeof(float));
        pile->shown_reveal = pile->reveal;
    }
    scene->pile_damage_count = 0;
    scene->pile_damage_overflow = false;
}

void render_sync_piles(Output *o)
{
    SnowScene *scene = &o->snow;
    if (scene->count <= 0)
        return;
    if (scene->pile_damage_overflow) {
        render_mark_all_dirty(o);
        return;
    }
    for (int i = 0; i < scene->pile_damage_count; i++)
        add_logical_pile_damage(o, scene->pile_damage[i]);
    scene->pile_damage_count = 0;

    for (int pi = 0; pi < scene->pile_count; pi++) {
        Pile *pile = &scene->piles[pi];
        if (!pile->present || pile->count <= 0 || !pile->shown_bins)
            continue;
        bool reveal_changed = fabsf(pile->reveal - pile->shown_reveal) > 0.002f;
        int first = -1;
        int last = -1;
        float min_top = pile->y;
        if (reveal_changed) {
            Rect r;
            r.x0 = (int)floorf(pile->x) - 2;
            r.y0 = (int)floorf(pile->y - pile->max_height) - 2;
            r.x1 = (int)ceilf(pile->x + pile->width) + 2;
            r.y1 = (int)ceilf(pile->y) + 3;
            add_logical_pile_damage(o, r);
        } else {
            for (int i = 0; i < pile->count; i++) {
                float d = fabsf(pile->bins[i] - pile->shown_bins[i]);
                if (d > PILE_DAMAGE_EPS) {
                    if (first < 0)
                        first = i;
                    last = i;
                    float h_old = pile->shown_bins[i];
                    float h_new = pile->bins[i];
                    float h_max = h_old > h_new ? h_old : h_new;
                    float top = pile->y - h_max;
                    if (top < min_top)
                        min_top = top;
                }
            }
        }
        if (reveal_changed || first >= 0) {
            if (first >= 0) {
                Rect r;
                float x0 = pile->x + (float)(first - 2) * 4.0f;
                float x1 = pile->x + (float)(last + 3) * 4.0f;
                float top = min_top < pile->y - pile->max_height ? min_top
                                                                 : pile->y - pile->max_height;
                r.x0 = (int)floorf(x0) - 2;
                r.y0 = (int)floorf(top) - 2;
                r.x1 = (int)ceilf(x1) + 2;
                r.y1 = (int)ceilf(pile->y) + 3;
                add_logical_pile_damage(o, r);
            }
            memcpy(pile->shown_bins, pile->bins, (size_t)pile->count * sizeof(float));
            pile->shown_reveal = pile->reveal;
        }
    }
}

static int64_t rect_area(const Rect *r)
{
    return (int64_t)(r->x1 - r->x0) * (int64_t)(r->y1 - r->y0);
}

static void damage_add(Rect *rects, int *count, int capacity, Rect r, int64_t threshold)
{
    int best = -1;
    int64_t best_cost = 0;
    for (int i = 0; i < *count; i++) {
        const Rect *e = &rects[i];
        int x0 = r.x0 < e->x0 ? r.x0 : e->x0;
        int y0 = r.y0 < e->y0 ? r.y0 : e->y0;
        int x1 = r.x1 > e->x1 ? r.x1 : e->x1;
        int y1 = r.y1 > e->y1 ? r.y1 : e->y1;
        int64_t box_area = (int64_t)(x1 - x0) * (int64_t)(y1 - y0);
        int64_t cost = box_area - rect_area(e) - rect_area(&r);
        if (best < 0 || cost < best_cost) {
            best = i;
            best_cost = cost;
        }
    }
    if (best >= 0 && best_cost <= threshold) {
        rect_union(&rects[best], &r);
        return;
    }
    if (*count < capacity)
        rects[(*count)++] = r;
}

static void damage_add_box(Output *o, Rect *rects, int *count, Rect r, int64_t threshold)
{
    if (!clip_rect(o, &r))
        return;
    damage_add(rects, count, o->damage_capacity, r, threshold);
}

static void damage_add_flake(Output *o, Rect *rects, int *count,
                             const Rect *target_boxes, int index)
{
    Rect boxes[3];
    int n = 0;
    Rect r;
    if (target_boxes) {
        r = target_boxes[index];
        if (clip_rect(o, &r))
            boxes[n++] = r;
    }
    if (o->last_boxes) {
        r = o->last_boxes[index];
        if (clip_rect(o, &r))
            boxes[n++] = r;
    }
    r = o->cur_boxes[index];
    if (clip_rect(o, &r))
        boxes[n++] = r;
    if (n == 0)
        return;
    if (n == 1) {
        damage_add(rects, count, o->damage_capacity, boxes[0], DAMAGE_MERGE_AREA);
        return;
    }
    int x0 = boxes[0].x0, y0 = boxes[0].y0, x1 = boxes[0].x1, y1 = boxes[0].y1;
    int64_t max_area = rect_area(&boxes[0]);
    for (int i = 1; i < n; i++) {
        if (boxes[i].x0 < x0)
            x0 = boxes[i].x0;
        if (boxes[i].y0 < y0)
            y0 = boxes[i].y0;
        if (boxes[i].x1 > x1)
            x1 = boxes[i].x1;
        if (boxes[i].y1 > y1)
            y1 = boxes[i].y1;
        int64_t a = rect_area(&boxes[i]);
        if (a > max_area)
            max_area = a;
    }
    Rect bbox = {x0, y0, x1, y1};
    if (rect_area(&bbox) <= max_area * 4) {
        damage_add(rects, count, o->damage_capacity, bbox, DAMAGE_MERGE_AREA);
        return;
    }
    for (int i = 0; i < n; i++)
        damage_add(rects, count, o->damage_capacity, boxes[i], DAMAGE_MERGE_AREA);
}

bool render_commit(Output *o, uint64_t now_ns)
{
    if (!o->configured || o->buffer_count <= 0 || o->buf_w <= 0 || o->buf_h <= 0)
        return false;

    Buffer *target = NULL;
    for (int i = 0; i < o->buffer_count; i++) {
        if (!o->buffers[i].busy) {
            target = &o->buffers[i];
            break;
        }
    }
    if (!target)
        return false;

    o->render_alpha = (float)(o->accum / FIXED_DT);
    compute_flake_boxes(o);
    int capacity = scene_capacity(&o->snow);

    if (target->full_dirty) {
        render_full(o, target);
        Rect full_rect = {0, 0, target->width, target->height};
        present_rect(target, &full_rect);
        wl_surface_damage_buffer(o->surface, 0, 0, target->width, target->height);
    } else if (o->damage_rects && o->cur_boxes) {
        Rect *rects = o->damage_rects;
        int count = 0;
        for (int index = 0; index < capacity; index++)
            damage_add_flake(o, rects, &count, target->boxes, index);
        for (int i = 0; i < target->pile_rect_count; i++)
            damage_add_box(o, rects, &count, target->pile_rects[i],
                           DAMAGE_MERGE_AREA);
        target->pile_rect_count = 0;

        bool full_damage = count > DAMAGE_DIRECT_MAX;
        for (int i = 0; i < count; i++) {
            Rect r = rects[i];
            clear_region(target, &r);
            draw_scene_region(o, target, &r);
            present_rect(target, &r);
            if (!full_damage)
                wl_surface_damage_buffer(o->surface, r.x0, r.y0, r.x1 - r.x0,
                                         r.y1 - r.y0);
        }
        if (full_damage)
            wl_surface_damage_buffer(o->surface, 0, 0, target->width, target->height);
    }
    if (capacity > 0 && o->cur_boxes && target->boxes) {
        memcpy(target->boxes, o->cur_boxes, (size_t)capacity * sizeof(Rect));
        if (o->last_boxes)
            memcpy(o->last_boxes, o->cur_boxes, (size_t)capacity * sizeof(Rect));
    }
    if (o->snow.count == 0 && capacity == 0)
        return false;

    if (!o->frame_cb) {
        o->frame_cb = wl_surface_frame(o->surface);
        if (o->frame_cb)
            wl_callback_add_listener(o->frame_cb, &frame_listener, o);
        o->frame_ready = false;
    }

    wl_surface_attach(o->surface, target->wl, 0, 0);
    wl_surface_commit(o->surface);
    target->busy = true;
    o->app->frames_committed++;
    (void)now_ns;
    return true;
}

bool render_commit_transparent(Output *o)
{
    if (!o->configured || o->buffer_count <= 0 || o->buf_w <= 0 || o->buf_h <= 0)
        return false;
    Buffer *target = NULL;
    for (int i = 0; i < o->buffer_count; i++) {
        if (!o->buffers[i].busy) {
            target = &o->buffers[i];
            break;
        }
    }
    if (!target)
        return false;

    memset(target->pixels, 0, target->size);
    Rect full_rect = {0, 0, target->width, target->height};
    present_rect(target, &full_rect);
    target->full_dirty = true;
    target->pile_rect_count = 0;

    wl_surface_attach(o->surface, target->wl, 0, 0);
    wl_surface_damage_buffer(o->surface, 0, 0, target->width, target->height);
    wl_surface_commit(o->surface);
    target->busy = true;
    o->frame_ready = (o->frame_cb == NULL);
    return true;
}

void render_mark_all_dirty(Output *o)
{
    for (int i = 0; i < o->buffer_count; i++) {
        o->buffers[i].full_dirty = true;
        o->buffers[i].pile_rect_count = 0;
    }
    sync_pile_snapshots(o);
}
