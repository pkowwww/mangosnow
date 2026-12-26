#include "mangosnow.h"
#include "render_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

TintLut tint_flake;
TintLut tint_accent;
TintLut tint_pile_light;
TintLut tint_highlight;
TintLut tint_stream;
uint8_t inv_alpha[256];

bool clip_rect(const Output *o, Rect *r)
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

void rect_union(Rect *dst, const Rect *src)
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

/* ---------- Buffer helpers ---------- */

void present_rect(Buffer *b, const Rect *r)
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
    const size_t src_stride = buffer_row_words(b) * sizeof(uint32_t);
    for (int y = y0; y < y1; y++) {
        memcpy(b->dmabuf + (size_t)y * (size_t)b->dmabuf_stride + offset,
               src + (size_t)y * src_stride + offset, row_bytes);
    }
}

void clear_region(Buffer *b, const Rect *r)
{
    int width = r->x1 - r->x0;
    if (width <= 0)
        return;
    size_t row_words = buffer_row_words(b);
    for (int y = r->y0; y < r->y1; y++) {
        uint32_t *row = b->pixels + (size_t)y * row_words + (size_t)r->x0;
        memset(row, 0, (size_t)width * sizeof(uint32_t));
    }
}

void clear_buffer(Buffer *b)
{
    size_t row_bytes = (size_t)b->width * sizeof(uint32_t);
    if ((size_t)b->stride == row_bytes) {
        memset(b->pixels, 0, row_bytes * (size_t)b->height);
        return;
    }
    size_t row_words = buffer_row_words(b);
    for (int y = 0; y < b->height; y++)
        memset(b->pixels + (size_t)y * row_words, 0, row_bytes);
}

int64_t rect_area(const Rect *r)
{
    return (int64_t)(r->x1 - r->x0) * (int64_t)(r->y1 - r->y0);
}
