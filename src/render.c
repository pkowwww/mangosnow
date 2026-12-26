#include "mangosnow.h"
#include "render_internal.h"

#include <string.h>
#include <time.h>
#include <wayland-client.h>

void tint_lut_build(TintLut *lut, SnowColor color)
{
    for (uint32_t a = 0; a < 256; a++) {
        uint32_t sr = (a * (uint32_t)color.r + 127u) / 255u;
        uint32_t sg = (a * (uint32_t)color.g + 127u) / 255u;
        uint32_t sb = (a * (uint32_t)color.b + 127u) / 255u;
        lut->premult[a] = (a << 24) | (sr << 16) | (sg << 8) | sb;
        lut->r[a] = (uint8_t)sr;
        lut->g[a] = (uint8_t)sg;
        lut->b[a] = (uint8_t)sb;
    }
}

void render_init(void)
{
    const SnowColor classic_flake = { 250, 247, 242 };
    const SnowColor classic_light = { 250, 247, 242 };
    const SnowColor classic_highlight = { 255, 253, 245 };
    const SnowColor classic_stream = { 245, 243, 238 };
    tint_lut_build(&tint_flake, classic_flake);
    tint_lut_build(&tint_accent, classic_flake);
    tint_lut_build(&tint_pile_light, classic_light);
    tint_lut_build(&tint_highlight, classic_highlight);
    tint_lut_build(&tint_stream, classic_stream);
    for (uint32_t a = 0; a < 256; a++)
        inv_alpha[a] = (uint8_t)(255u - a);
}

void render_set_palette(const Config *cfg)
{
    tint_lut_build(&tint_flake, cfg->colors.flake);
    tint_lut_build(&tint_accent, cfg->colors.flake_accent);
    tint_lut_build(&tint_pile_light, cfg->colors.pile_light);
    tint_lut_build(&tint_highlight, cfg->colors.highlight);
    tint_lut_build(&tint_stream, cfg->colors.stream);
}

uint64_t monotonic_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}
