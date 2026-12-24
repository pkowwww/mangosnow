#include "mangosnow.h"
#include "render_internal.h"

#include <string.h>
#include <time.h>
#include <wayland-client.h>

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
