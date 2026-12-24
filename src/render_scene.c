#include "mangosnow.h"
#include "render_internal.h"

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
}

int scene_capacity(const SnowScene *scene)
{
    if (scene->count <= 0)
        return 0;
    return scene->count + MAX_DEBRIS;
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
}

