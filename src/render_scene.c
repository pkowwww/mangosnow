#include "mangosnow.h"
#include "render_internal.h"
#include "thread_pool.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

void draw_scene_region(const Output *o, Buffer *b, const Rect *clip)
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
    draw_fx_region(o, b, clip);
}

typedef struct {
    const Output *o;
    Buffer *b;
    int strip_h;
} FullRenderJob;

/* Clears and redraws one horizontal strip. Strips are independent pixel
 * ranges, so workers never touch the same buffer rows. */
static void render_strip(void *ctx, int task)
{
    const FullRenderJob *job = ctx;
    const Output *o = job->o;
    Buffer *b = job->b;
    int y0 = task * job->strip_h;
    int y1 = y0 + job->strip_h;
    if (y1 > b->height)
        y1 = b->height;
    if (y0 >= y1)
        return;

    size_t row_bytes = (size_t)b->width * sizeof(uint32_t);
    size_t row_words = buffer_row_words(b);
    if ((size_t)b->stride == row_bytes) {
        memset(b->pixels + (size_t)y0 * row_words, 0,
               row_bytes * (size_t)(y1 - y0));
    } else {
        for (int y = y0; y < y1; y++)
            memset(b->pixels + (size_t)y * row_words, 0, row_bytes);
    }
    Rect clip = {0, y0, b->width, y1};
    draw_scene_region(o, b, &clip);
}

/* Full-frame redraw split into strips across the worker pool. */
void render_scene_full(const Output *o, Buffer *b)
{
    if (!b || b->width <= 0 || b->height <= 0 || !b->pixels)
        return;
    int workers = thread_pool_worker_count(o->app->pool) + 1;
    int target_strips = workers * 4;
    if (target_strips < 1)
        target_strips = 1;
    int strip_h = (b->height + target_strips - 1) / target_strips;
    if (strip_h < 16)
        strip_h = 16;
    if (strip_h > b->height)
        strip_h = b->height;
    int strips = (b->height + strip_h - 1) / strip_h;
    FullRenderJob job = {.o = o, .b = b, .strip_h = strip_h};
    thread_pool_parallel_for(o->app->pool, strips, render_strip, &job);
}

int scene_capacity(const SnowScene *scene)
{
    if (scene->count <= 0)
        return 0;
    return scene->count + MAX_DEBRIS + MAX_FX;
}

void compute_one_box(Output *o, const Flake *f, int index)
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
    if (flake_rotates(&o->app->cfg, f)) {
        float angle = flake_spin_angle(o, f);
        float half = (float)size * 0.5f * (fabsf(cosf(angle)) + fabsf(sinf(angle))) + 1.0f;
        float cx = rx * scale_x;
        float cy = ry * scale_y;
        int x0 = (int)floorf(cx - half);
        int y0 = (int)floorf(cy - half);
        int x1 = (int)ceilf(cx + half);
        int y1 = (int)ceilf(cy + half);
        o->cur_boxes[index] = (Rect){x0, y0, x1, y1};
        return;
    }
    float left = rx * scale_x - (float)size * 0.5f;
    float top = ry * scale_y - (float)size * 0.5f;
    int x0 = (int)floorf(left);
    int y0 = (int)floorf(top);
    o->cur_boxes[index] = (Rect){x0, y0, x0 + size + 1, y0 + size + 1};
}

void compute_flake_boxes(Output *o)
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
    int fx_base = base + MAX_DEBRIS;
    for (int j = 0; j < MAX_FX; j++) {
        int index = fx_base + j;
        o->cur_sprites[index] = NULL;
        if (j < scene->fx_count && scene->fx[j].active)
            o->cur_boxes[index] = fx_particle_box(o, &scene->fx[j]);
        else
            o->cur_boxes[index] = (Rect){0, 0, 0, 0};
    }
}

