#include "mangosnow.h"

#include <math.h>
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

static bool rects_overlap(const Rect *a, const Rect *b)
{
    return a->x0 <= b->x1 && b->x0 <= a->x1 && a->y0 <= b->y1 && b->y0 <= a->y1;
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

/* ---------- Flake sprites ---------- */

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

    int size = sp->size;
    const uint8_t *mask = sp->alpha;
    size_t row_words = (size_t)b->width;
    int mask_x0 = x0 - box->x0;
    int mask_y0 = y0 - box->y0;

    for (int y = y0; y < y1; y++) {
        const uint8_t *mrow = mask + (size_t)(mask_y0 + (y - y0)) * (size_t)size +
                              (size_t)mask_x0;
        uint32_t *drow = b->pixels + (size_t)y * row_words + (size_t)x0;
        int count = x1 - x0;
        for (int k = 0; k < count; k++) {
            uint32_t m = mrow[k];
            if (!m)
                continue;
            uint32_t sa = (m * (uint32_t)alpha + 127u) / 255u;
            if (!sa)
                continue;
            uint32_t out = drow[k];
            if (out == 0) {
                drow[k] = tint_premult[sa];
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
            drow[k] = (a << 24) | (r << 16) | (g << 8) | bv;
        }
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

static void compute_flake_boxes(Output *o)
{
    SnowScene *scene = &o->snow;
    float scale_x = o->px_scale_x > 0.0f ? o->px_scale_x : 1.0f;
    float scale_y = o->px_scale_y > 0.0f ? o->px_scale_y : 1.0f;
    float scale = (scale_x + scale_y) * 0.5f;

    for (int i = 0; i < scene->count; i++) {
        const Flake *f = &scene->flakes[i];
        const Sprite *sp = sprites_pick(&o->app->sprites, f->shape, f->radius, scale);
        o->cur_sprites[i] = sp;
        if (!sp) {
            o->cur_boxes[i] = (Rect){0, 0, 0, 0};
            continue;
        }
        int size = sp->size;
        int left = (int)lroundf(f->x * scale_x - (float)size * 0.5f);
        int top = (int)lroundf(f->y * scale_y - (float)size * 0.5f);
        o->cur_boxes[i] = (Rect){left, top, left + size, top + size};
    }

    int base = scene->count;
    for (int j = 0; j < MAX_DEBRIS; j++) {
        int index = base + j;
        if (j >= scene->debris_count) {
            o->cur_sprites[index] = NULL;
            o->cur_boxes[index] = (Rect){0, 0, 0, 0};
            continue;
        }
        const Flake *f = &scene->debris[j];
        const Sprite *sp = sprites_pick(&o->app->sprites, f->shape, f->radius, scale);
        o->cur_sprites[index] = sp;
        if (!sp) {
            o->cur_boxes[index] = (Rect){0, 0, 0, 0};
            continue;
        }
        int size = sp->size;
        int left = (int)lroundf(f->x * scale_x - (float)size * 0.5f);
        int top = (int)lroundf(f->y * scale_y - (float)size * 0.5f);
        o->cur_boxes[index] = (Rect){left, top, left + size, top + size};
    }
}

static void damage_rect(Output *o, Buffer *b, Rect r)
{
    if (!clip_rect(o, &r))
        return;
    clear_region(b, &r);
    draw_scene_region(o, b, &r);
    wl_surface_damage_buffer(o->surface, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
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

    compute_flake_boxes(o);
    int capacity = scene_capacity(&o->snow);

    if (target->full_dirty) {
        render_full(o, target);
        wl_surface_damage_buffer(o->surface, 0, 0, target->width, target->height);
    } else {
        int count = o->snow.count;
        for (int i = 0; i < capacity; i++) {
            Rect old_box = target->boxes[i];
            Rect new_box = o->cur_boxes[i];
            Rect oc = old_box;
            Rect nc = new_box;
            bool oh = clip_rect(o, &oc);
            bool nh = clip_rect(o, &nc);
            if (!oh && !nh)
                continue;
            if (oh && nh) {
                if (oc.x0 == nc.x0 && oc.y0 == nc.y0 && oc.x1 == nc.x1 && oc.y1 == nc.y1)
                    continue;
                if (rects_overlap(&oc, &nc)) {
                    Rect merged = oc;
                    rect_union(&merged, &nc);
                    damage_rect(o, target, merged);
                } else {
                    damage_rect(o, target, oc);
                    damage_rect(o, target, nc);
                }
            } else if (oh) {
                damage_rect(o, target, oc);
            } else {
                damage_rect(o, target, nc);
            }
            target->boxes[i] = new_box;
        }
        for (int i = 0; i < target->pile_rect_count; i++) {
            Rect r = target->pile_rects[i];
            damage_rect(o, target, r);
        }
        target->pile_rect_count = 0;
        if (count == 0 && capacity == 0)
            return false;
    }

    if (capacity > 0 && o->cur_boxes && target->boxes)
        memcpy(target->boxes, o->cur_boxes, (size_t)capacity * sizeof(Rect));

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
