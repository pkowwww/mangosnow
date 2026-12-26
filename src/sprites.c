#include "mangosnow.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SNOW_PI 3.14159265358979323846f

/* Geometric size levels: each level is about 15% larger than the previous one. */
static const int LEVEL_SIZES[] = {
    4, 5, 6, 7, 8, 9, 10, 12, 14, 16, 18, 21, 24, 28,
    32, 37, 43, 49, 57, 65, 75, 86, 99, 114, 131, 151,
};

static float smoothstep(float edge0, float edge1, float x)
{
    float t = (x - edge0) / (edge1 - edge0);
    if (t < 0.0f)
        t = 0.0f;
    else if (t > 1.0f)
        t = 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

static float segment_distance(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = px - ax;
    float vy = py - ay;
    float dx = bx - ax;
    float dy = by - ay;
    float len2 = dx * dx + dy * dy;
    float t = len2 > 1e-12f ? (vx * dx + vy * dy) / len2 : 0.0f;
    if (t < 0.0f)
        t = 0.0f;
    else if (t > 1.0f)
        t = 1.0f;
    float ex = vx - dx * t;
    float ey = vy - dy * t;
    return sqrtf(ex * ex + ey * ey);
}

static float crystal_alpha(int index, float x, float y, int size)
{
    float radius = sqrtf(x * x + y * y);
    float sector = SNOW_PI / 3.0f;
    float angle = atan2f(y, x) + sector * 0.5f;
    angle = fmodf(angle, sector);
    if (angle < 0.0f)
        angle += sector;
    angle -= sector * 0.5f;
    float px = radius * cosf(angle);
    float py = radius * fabsf(sinf(angle));

    float arm;
    float branch_at[2] = {0.0f, 0.0f};
    float branch_len[2] = {0.0f, 0.0f};
    int branch_count;
    float plate;

    switch (index) {
    case 0:
        arm = 0.88f;
        branch_count = 2;
        branch_at[0] = 0.45f;
        branch_len[0] = 0.25f;
        branch_at[1] = 0.70f;
        branch_len[1] = 0.17f;
        plate = 0.0f;
        break;
    case 1:
        arm = 0.86f;
        branch_count = 1;
        branch_at[0] = 0.55f;
        branch_len[0] = 0.27f;
        plate = 0.0f;
        break;
    default:
        arm = 0.84f;
        branch_count = 1;
        branch_at[0] = 0.62f;
        branch_len[0] = 0.22f;
        plate = 0.30f;
        break;
    }

    float distance = segment_distance(px, py, 0.0f, 0.0f, arm, 0.0f);
    for (int b = 0; b < branch_count; b++) {
        float sx = arm * branch_at[b];
        float ex = sx + branch_len[b] * 0.5f;
        float ey = branch_len[b] * 0.8660254f;
        float d = segment_distance(px, py, sx, 0.0f, ex, ey);
        if (d < distance)
            distance = d;
    }

    float pixel = 2.0f / (float)size;
    float half_width = fmaxf(0.04f, pixel * 0.5f);
    float alpha = 1.0f - smoothstep(half_width, half_width + pixel, distance);
    float falloff = distance / 0.12f;
    alpha = fmaxf(alpha, 0.18f * expf(-falloff * falloff));

    if (plate > 0.0f) {
        float edge = px * 0.8660244f + py * 0.5f - plate * 0.8660244f;
        alpha = fmaxf(alpha, 0.55f * (1.0f - smoothstep(-pixel, pixel, edge)));
    }

    return alpha * (1.0f - smoothstep(0.9f, 1.0f, radius));
}

static float round_sprite_alpha(SpriteShape shape, float x, float y)
{
    float radius = sqrtf(x * x + y * y);
    switch (shape) {
    case SHAPE_DOT:
        return 1.0f - smoothstep(0.45f, 0.98f, radius);
    case SHAPE_SOFT: {
        float r = radius / 0.45f;
        return expf(-r * r * 1.4f) * (1.0f - smoothstep(0.85f, 1.0f, radius));
    }
    case SHAPE_BOKEH:
        return 0.9f * (1.0f - smoothstep(0.3f, 1.0f, radius));
    default:
        return 0.0f;
    }
}

/* Leaf blade: the intersection of two vertically offset circles — a pointed
 * lens — with a short stem hanging off the lower tip. */
static float leaf_alpha(float x, float y, int size)
{
    float d1 = sqrtf(x * x + (y - 0.32f) * (y - 0.32f));
    float d2 = sqrtf(x * x + (y + 0.32f) * (y + 0.32f));
    float d = d1 > d2 ? d1 : d2;
    float r = 0.72f;
    float pixel = 2.0f / (float)size;
    float alpha = 1.0f - smoothstep(r - pixel, r + pixel, d);
    float stem = segment_distance(x, y, 0.0f, -0.60f, 0.0f, -0.95f);
    alpha = fmaxf(alpha, 1.0f - smoothstep(0.045f, 0.045f + pixel, stem));
    return alpha * (1.0f - smoothstep(0.96f, 1.0f, sqrtf(x * x + y * y)));
}

/* Cherry-blossom petal: a rounded fan built from two top circles and a lower
 * one, leaving a small notch at the top. */
static float petal_alpha(float x, float y, int size)
{
    float d1 = sqrtf((x + 0.22f) * (x + 0.22f) + (y - 0.26f) * (y - 0.26f));
    float d2 = sqrtf((x - 0.22f) * (x - 0.22f) + (y - 0.26f) * (y - 0.26f));
    float d3 = sqrtf(x * x + (y + 0.22f) * (y + 0.22f));
    float d = d1 < d2 ? d1 : d2;
    if (d3 < d)
        d = d3;
    float r = 0.52f;
    float pixel = 2.0f / (float)size;
    float alpha = 1.0f - smoothstep(r - pixel, r + pixel, d);
    return alpha * (1.0f - smoothstep(0.94f, 1.0f, sqrtf(x * x + y * y)));
}

static uint8_t *rasterize(SpriteShape shape, int size)
{
    size_t count = (size_t)size * (size_t)size;
    uint8_t *alpha = malloc(count);
    if (!alpha)
        return NULL;

    float inv_size = 1.0f / (float)size;
    bool crystal = shape >= SHAPE_CRYSTAL0 && shape <= SHAPE_CRYSTAL2;
    int crystal_index = crystal ? (int)shape - (int)SHAPE_CRYSTAL0 : 0;

    for (int py = 0; py < size; py++) {
        float y = (((float)py + 0.5f) * inv_size) * 2.0f - 1.0f;
        for (int px = 0; px < size; px++) {
            float x = (((float)px + 0.5f) * inv_size) * 2.0f - 1.0f;
            float a;
            if (crystal)
                a = crystal_alpha(crystal_index, x, y, size);
            else if (shape == SHAPE_LEAF)
                a = leaf_alpha(x, y, size);
            else if (shape == SHAPE_PETAL)
                a = petal_alpha(x, y, size);
            else
                a = round_sprite_alpha(shape, x, y);
            if (a < 0.0f)
                a = 0.0f;
            else if (a > 1.0f)
                a = 1.0f;
            alpha[(size_t)py * (size_t)size + (size_t)px] = (uint8_t)lroundf(a * 255.0f);
        }
    }
    return alpha;
}

bool sprites_init(Sprites *sprites)
{
    memset(sprites, 0, sizeof(*sprites));
    int levels = (int)(sizeof(LEVEL_SIZES) / sizeof(LEVEL_SIZES[0]));
    if (levels > (int)(sizeof(sprites->sizes) / sizeof(sprites->sizes[0])))
        levels = (int)(sizeof(sprites->sizes) / sizeof(sprites->sizes[0]));
    sprites->level_count = levels;
    for (int i = 0; i < levels; i++)
        sprites->sizes[i] = LEVEL_SIZES[i];

    for (int s = 0; s < (int)SHAPE_COUNT; s++) {
        for (int l = 0; l < levels; l++) {
            int size = sprites->sizes[l];
            uint8_t *pixels = rasterize((SpriteShape)s, size);
            if (!pixels) {
                sprites_free(sprites);
                return false;
            }
            sprites->sheets[s][l].size = size;
            sprites->sheets[s][l].alpha = pixels;
        }
    }
    return true;
}

void sprites_free(Sprites *sprites)
{
    if (!sprites)
        return;
    for (int s = 0; s < (int)SHAPE_COUNT; s++) {
        for (int l = 0; l < sprites->level_count; l++) {
            free(sprites->sheets[s][l].alpha);
            sprites->sheets[s][l].alpha = NULL;
            sprites->sheets[s][l].size = 0;
        }
    }
    sprites->level_count = 0;
}

float sprite_shape_extent(SpriteShape shape)
{
    switch (shape) {
    case SHAPE_DOT:
        return 1.0f / 0.7f;
    case SHAPE_SOFT:
        return 2.0f;
    case SHAPE_BOKEH:
        return 1.0f / 0.65f;
    case SHAPE_CRYSTAL0:
    case SHAPE_CRYSTAL1:
    case SHAPE_CRYSTAL2:
        return 1.55f;
    case SHAPE_LEAF:
        return 1.25f;
    case SHAPE_PETAL:
        return 1.15f;
    default:
        return 1.0f;
    }
}

const Sprite *sprites_pick(const Sprites *sprites, SpriteShape shape, float radius, float scale)
{
    if ((int)shape < 0 || shape >= SHAPE_COUNT || sprites->level_count <= 0)
        return NULL;
    float target = 2.0f * radius * sprite_shape_extent(shape) * scale;
    int lo = 0;
    int hi = sprites->level_count - 1;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if ((float)sprites->sizes[mid] < target)
            lo = mid + 1;
        else
            hi = mid;
    }
    int best = lo;
    if (lo > 0 && fabsf((float)sprites->sizes[lo - 1] - target) <=
                      fabsf((float)sprites->sizes[lo] - target))
        best = lo - 1;
    const Sprite *sprite = &sprites->sheets[(int)shape][best];
    return sprite->alpha ? sprite : NULL;
}
