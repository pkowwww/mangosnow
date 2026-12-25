#include "mangosnow.h"
#include "render_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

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

static void draw_ball_one(const SnowScene *scene, Buffer *b, const Rect *clip,
                          int index, float scale_x, float scale_y, float alpha_t)
{
    const Snowball *ball = &scene->balls[index];
    int depth = render_ball_depth(scene, index);
    int root = render_ball_root(scene, index);
    bool complete = render_ball_stack_size(scene, root) >= MAX_SNOWBALL_STACK;

    float lx = ball->prev_x + (ball->x - ball->prev_x) * alpha_t;
    float ly = ball->prev_y + (ball->y - ball->prev_y) * alpha_t;
    float lr = ball->prev_r + (ball->r - ball->prev_r) * alpha_t;
    float cx = lx * scale_x;
    float cy = ly * scale_y;
    float radius = lr * (scale_x + scale_y) * 0.5f;
    if (radius < 0.5f)
        return;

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
        return;

    float px = 1.0f / radius;
    float edge = 1.0f + 0.6f * px;
    float edge2 = edge * edge;
    size_t row_words = (size_t)b->width;

    for (int py = y0; py < y1; py++) {
        float dy = ((float)py + 0.5f - cy) * px;
        uint32_t *row = b->pixels + (size_t)py * row_words;
        for (int px_i = x0; px_i < x1; px_i++) {
            float dx = ((float)px_i + 0.5f - cx) * px;
            float d2 = dx * dx + dy * dy;
            if (d2 >= edge2)
                continue;
            float d = sqrtf(d2);
            float cover = (1.0f - d) * radius + 0.5f;
            if (cover <= 0.0f)
                continue;
            if (cover > 1.0f)
                cover = 1.0f;

            float shade = dy * 0.5f + 0.5f;
            if (shade < 0.0f)
                shade = 0.0f;
            else if (shade > 1.0f)
                shade = 1.0f;
            shade *= 0.85f;
            float sr = 250.0f + (208.0f - 250.0f) * shade;
            float sg = 247.0f + (202.0f - 247.0f) * shade;
            float sb = 242.0f + (193.0f - 242.0f) * shade;

            if (d > 0.88f) {
                float rim = (d - 0.88f) * (1.0f / 0.12f);
                if (rim > 1.0f)
                    rim = 1.0f;
                rim *= 0.34f;
                sr = sr * (1.0f - rim) + 162.0f * rim;
                sg = sg * (1.0f - rim) + 154.0f * rim;
                sb = sb * (1.0f - rim) + 143.0f * rim;
            }

            float hx = dx + 0.32f;
            float hy = dy + 0.36f;
            float hd2 = hx * hx + hy * hy;
            if (hd2 < 0.12f) {
                float hl = 1.0f - hd2 * (1.0f / 0.12f);
                hl *= hl * 0.30f;
                sr += (255.0f - sr) * hl;
                sg += (253.0f - sg) * hl;
                sb += (248.0f - sb) * hl;
            }

            float pr = sr * cover;
            float pg = sg * cover;
            float pb = sb * cover;
            float pa = cover;

            if (complete) {
                if (depth == 1) {
                    float b0 = circle_cover_norm(dx, dy, 0.0f, -0.24f, 0.09f, px);
                    float b1 = circle_cover_norm(dx, dy, 0.0f, 0.22f, 0.09f, px);
                    ball_overlay_color(&pr, &pg, &pb, &pa, 60.0f, 48.0f, 38.0f,
                                       b0 > b1 ? b0 : b1);
                } else if (depth == 2) {
                    float eye_l = circle_cover_norm(dx, dy, -0.27f, -0.14f, 0.09f, px);
                    float eye_r = circle_cover_norm(dx, dy, 0.27f, -0.14f, 0.09f, px);
                    ball_overlay_color(&pr, &pg, &pb, &pa, 52.0f, 42.0f, 32.0f,
                                       eye_l > eye_r ? eye_l : eye_r);
                    float nose = segment_cover_norm(dx, dy, 0.02f, 0.05f,
                                                    0.42f, 0.14f, 0.06f, px);
                    ball_overlay_color(&pr, &pg, &pb, &pa, 240.0f, 140.0f, 46.0f,
                                       nose);
                }
            }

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

void draw_balls_region(const Output *o, Buffer *b, const Rect *clip)
{
    const SnowScene *scene = &o->snow;
    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float alpha_t = o->render_alpha;
    if (alpha_t < 0.0f)
        alpha_t = 0.0f;
    else if (alpha_t > 1.0f)
        alpha_t = 1.0f;

    for (int depth = 0; depth < MAX_SNOWBALL_STACK; depth++) {
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            const Snowball *ball = &scene->balls[i];
            if (!ball->active || render_ball_depth(scene, i) != depth)
                continue;
            draw_ball_one(scene, b, clip, i, scale_x, scale_y, alpha_t);
        }
    }
}

