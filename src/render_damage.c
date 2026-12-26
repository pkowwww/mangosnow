#include "mangosnow.h"
#include "render_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

void buffer_add_pile_rect(Output *o, Buffer *b, Rect r)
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

void add_logical_pile_damage(Output *o, Rect r)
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

void sync_pile_snapshots(Output *o)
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
        bool reveal_changed = fabsf(pile->reveal - pile->shown_reveal) > 0.0f;
        int first = -1;
        int last = -1;
        float min_top = pile->y;
        if (reveal_changed) {
            Rect r;
            r.x0 = (int)floorf(pile->x - PILE_RENDER_PAD_X) - 1;
            r.y0 = (int)floorf(pile->y - pile->max_height - PILE_RENDER_PAD_TOP) - 1;
            r.x1 = (int)ceilf(pile->x + pile->width + PILE_RENDER_PAD_X) + 1;
            r.y1 = (int)ceilf(pile->y + PILE_RENDER_PAD_BOTTOM) + 1;
            add_logical_pile_damage(o, r);
        } else {
            for (int i = 0; i < pile->count; i++) {
                float d = fabsf(pile->bins[i] - pile->shown_bins[i]);
                if (d > 0.0f) {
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
                float x0 = pile->x + (float)first * 4.0f - PILE_RENDER_PAD_X;
                float x1 = pile->x + (float)(last + 1) * 4.0f + PILE_RENDER_PAD_X;
                float top = min_top < pile->y - pile->max_height ? min_top
                                                                 : pile->y - pile->max_height;
                r.x0 = (int)floorf(x0) - 1;
                r.y0 = (int)floorf(top - PILE_RENDER_PAD_TOP) - 1;
                r.x1 = (int)ceilf(x1) + 1;
                r.y1 = (int)ceilf(pile->y + PILE_RENDER_PAD_BOTTOM) + 1;
                add_logical_pile_damage(o, r);
            }
            memcpy(pile->shown_bins, pile->bins, (size_t)pile->count * sizeof(float));
            pile->shown_reveal = pile->reveal;
        }
    }
}


void damage_add(Rect *rects, int *count, int capacity, Rect r, int64_t threshold)
{
    int best = -1;
    int64_t best_cost = 0;
    int64_t r_area = rect_area(&r);
    for (int i = 0; i < *count; i++) {
        const Rect *e = &rects[i];
        if (r.x0 >= e->x0 && r.y0 >= e->y0 && r.x1 <= e->x1 && r.y1 <= e->y1)
            return;
        int x0 = r.x0 < e->x0 ? r.x0 : e->x0;
        int y0 = r.y0 < e->y0 ? r.y0 : e->y0;
        int x1 = r.x1 > e->x1 ? r.x1 : e->x1;
        int y1 = r.y1 > e->y1 ? r.y1 : e->y1;
        int64_t box_area = (int64_t)(x1 - x0) * (int64_t)(y1 - y0);
        int64_t cost = box_area - rect_area(e) - r_area;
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

void damage_add_box(Output *o, Rect *rects, int *count, Rect r, int64_t threshold)
{
    if (!clip_rect(o, &r))
        return;
    damage_add(rects, count, o->damage_capacity, r, threshold);
}

void damage_add_flake(Output *o, Rect *rects, int *count,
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

static void frame_done(void *data, struct wl_callback *callback, uint32_t time_ms)
{
    (void)time_ms;
    Output *o = data;
    if (o->frame_cb == callback)
        o->frame_cb = NULL;
    o->frame_ready = true;

    /* Frame callbacks arrive at display vblank. Render immediately when the
     * configured cap is at or above the refresh rate; for lower caps skip
     * whole vblanks with a fractional accumulator so the long-term rate
     * matches cfg.fps without drifting past a vblank deadline. */
    uint64_t now = monotonic_ns();
    o->next_frame_ns = now;
    int fps = o->app->cfg.fps > 0 ? o->app->cfg.fps : 60;
    uint64_t period = (uint64_t)1000000000 / (uint64_t)fps;
    uint64_t refresh = o->refresh_ns > 0 ? o->refresh_ns : (uint64_t)16666667;
    if (period > refresh) {
        double extra = (double)(period - refresh) / (double)refresh;
        o->pace_acc += extra;
        int skips = (int)o->pace_acc;
        if (skips > 0) {
            if (skips > 1000)
                skips = 1000;
            o->pace_acc -= (double)skips;
            o->next_frame_ns = now + (uint64_t)skips * refresh + refresh / 16u;
        }
    } else {
        o->pace_acc = 0.0;
    }
    wl_callback_destroy(callback);
}

static const struct wl_callback_listener frame_listener = {
    .done = frame_done,
};

static bool render_full(Output *o, Buffer *b)
{
    render_scene_full(o, b);
    Rect full = {0, 0, b->width, b->height};
    present_rect(b, &full);
    b->full_dirty = false;
    b->pile_rect_count = 0;
    return true;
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

    bool full_surface_damage = false;
    if (target->full_dirty) {
        render_full(o, target);
        full_surface_damage = true;
    } else if (o->snow.count > 350) {
        /* Dense scenes touch enough pixels that collecting and applying many
         * small damage rectangles costs more than one parallel full redraw. */
        render_full(o, target);
        full_surface_damage = true;
    } else if (o->damage_rects && o->cur_boxes) {
        /* Repaint only the regions whose content differs from the frame
         * already stored in this buffer, then pass the same small damage
         * rectangles to the compositor so mango can update just those areas
         * instead of recompositing the whole transparent layer. */
        Rect *rects = o->damage_rects;
        int count = 0;
        for (int index = 0; index < capacity; index++)
            damage_add_flake(o, rects, &count, target->boxes, index);
        for (int i = 0; i < target->pile_rect_count; i++)
            damage_add_box(o, rects, &count, target->pile_rects[i],
                           DAMAGE_MERGE_AREA);
        target->pile_rect_count = 0;

        int64_t damage_area = 0;
        for (int i = 0; i < count; i++)
            damage_area += rect_area(&rects[i]);
        int64_t partial_limit = (int64_t)target->width * (int64_t)target->height / 8;

        if (damage_area > partial_limit) {
            render_full(o, target);
            full_surface_damage = true;
        } else {
            for (int i = 0; i < count; i++) {
                Rect r = rects[i];
                clear_region(target, &r);
                draw_scene_region(o, target, &r);
                present_rect(target, &r);
                wl_surface_damage_buffer(o->surface, r.x0, r.y0,
                                         r.x1 - r.x0, r.y1 - r.y0);
            }
        }
    } else {
        render_full(o, target);
        full_surface_damage = true;
    }
    if (full_surface_damage)
        wl_surface_damage_buffer(o->surface, 0, 0, target->width, target->height);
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

    clear_buffer(target);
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
