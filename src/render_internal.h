#ifndef RENDER_INTERNAL_H
#define RENDER_INTERNAL_H

#include "mangosnow.h"

#define SNOW_R 250u
#define SNOW_G 247u
#define SNOW_B 242u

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

extern uint32_t tint_premult[256];
extern uint8_t tint_r[256];
extern uint8_t tint_g[256];
extern uint8_t tint_b[256];
extern uint8_t inv_alpha[256];

static inline size_t buffer_row_words(const Buffer *b)
{
    return (size_t)b->stride / 4u;
}

/* Rounds non-negative values to nearest like lroundf(), without a libm call
 * in the per-pixel rasteriser loops. */
static inline uint32_t fast_round_u32(float v)
{
    return (uint32_t)(v + 0.5f);
}

bool clip_rect(const Output *o, Rect *r);
void rect_union(Rect *dst, const Rect *src);
int64_t rect_area(const Rect *r);
void present_rect(Buffer *b, const Rect *r);
void clear_region(Buffer *b, const Rect *r);
void clear_buffer(Buffer *b);

void pile_blend_pixel(uint32_t *dst, uint32_t a, uint32_t sr, uint32_t sg, uint32_t sb);
void draw_piles_region(const Output *o, Buffer *b, const Rect *clip);
void draw_balls_region(const Output *o, Buffer *b, const Rect *clip);
void draw_flake_cached(const Output *o, Buffer *b, const Flake *f, int index,
                       const Rect *clip);
void draw_scene_region(const Output *o, Buffer *b, const Rect *clip);
void render_scene_full(const Output *o, Buffer *b);

void flake_render_pos(const Output *o, const Flake *f, float *x, float *y);
int scene_capacity(const SnowScene *scene);
void compute_one_box(Output *o, const Flake *f, int index);
void compute_flake_boxes(Output *o);

void buffer_add_pile_rect(Output *o, Buffer *b, Rect r);
void add_logical_pile_damage(Output *o, Rect r);
void sync_pile_snapshots(Output *o);
void damage_add(Rect *rects, int *count, int capacity, Rect r, int64_t threshold);
void damage_add_box(Output *o, Rect *rects, int *count, Rect r, int64_t threshold);
void damage_add_flake(Output *o, Rect *rects, int *count, const Rect *boxes, int index);

#endif /* RENDER_INTERNAL_H */
