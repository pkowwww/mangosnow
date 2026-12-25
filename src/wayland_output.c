#include "mangosnow.h"
#include "wayland_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>
#include <gbm.h>
#include <drm_fourcc.h>

#include "fractional-scale-v1-protocol.h"
#include "linux-dmabuf-unstable-v1-protocol.h"
#include "viewporter-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

void copy_string(char *dst, size_t cap, const char *src)
{
    if (!src)
        src = "";
    size_t n = strlen(src);
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static uint32_t name_hash(const char *name)
{
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h;
}

static uint32_t layer_from_config(SnowLayer layer)
{
    switch (layer) {
    case SNOW_LAYER_BACKGROUND:
        return ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;
    case SNOW_LAYER_BOTTOM:
        return ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM;
    case SNOW_LAYER_TOP:
        return ZWLR_LAYER_SHELL_V1_LAYER_TOP;
    case SNOW_LAYER_OVERLAY:
    default:
        return ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
    }
}


void destroy_output(App *app, Output *o)
{
    if (o->frame_cb) {
        wl_callback_destroy(o->frame_cb);
        o->frame_cb = NULL;
    }
    destroy_buffers(o);
    if (o->fractional) {
        wp_fractional_scale_v1_destroy(o->fractional);
        o->fractional = NULL;
    }
    if (o->viewport) {
        wp_viewport_destroy(o->viewport);
        o->viewport = NULL;
    }
    if (o->layer_surface) {
        zwlr_layer_surface_v1_destroy(o->layer_surface);
        o->layer_surface = NULL;
    }
    if (o->surface) {
        wl_surface_destroy(o->surface);
        o->surface = NULL;
    }
    snow_free(&o->snow);
    free(o->cur_boxes);
    free(o->last_boxes);
    free(o->damage_rects);
    free(o->cur_sprites);

    for (int i = 0; i < app->output_count; i++) {
        if (app->outputs[i] == o) {
            for (int j = i + 1; j < app->output_count; j++)
                app->outputs[j - 1] = app->outputs[j];
            app->output_count--;
            break;
        }
    }
    free(o);
}


static void fractional_preferred_scale(void *data, struct wp_fractional_scale_v1 *fractional,
                                       uint32_t scale)
{
    (void)fractional;
    Output *o = data;
    double next = (double)scale / 120.0;
    if (next < 0.1 || fabs(next - o->scale) < 0.001)
        return;
    o->scale = next;
    if (o->buffer_count > 0)
        o->need_realloc = true;
}

static const struct wp_fractional_scale_v1_listener fractional_listener = {
    .preferred_scale = fractional_preferred_scale,
};

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface,
                            uint32_t serial, uint32_t width, uint32_t height)
{
    (void)width;
    (void)height;
    Output *o = data;
    zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
    if (!o->configured) {
        o->configured = true;
        o->frame_ready = (o->frame_cb == NULL);
        o->next_frame_ns = 0;
    }
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *layer_surface)
{
    (void)layer_surface;
    Output *o = data;
    o->close_requested = true;
    o->app->need_reconcile = true;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

bool output_prepare_buffers(Output *o)
{
    App *app = o->app;
    if (o->buffer_count > 0 && !o->need_realloc)
        return true;
    if (o->need_realloc) {
        for (int i = 0; i < o->buffer_count; i++) {
            if (o->buffers[i].busy)
                return false;
        }
        destroy_buffers(o);
        o->need_realloc = false;
    }

    bool use_viewport = app->viewporter && (o->fractional || fabs(o->scale - round(o->scale)) > 0.001);
    if (use_viewport) {
        int bw = (int)llround((double)o->logical_w * o->scale);
        int bh = (int)llround((double)o->logical_h * o->scale);
        o->buf_w = bw > 0 ? bw : 1;
        o->buf_h = bh > 0 ? bh : 1;
        if (!o->viewport)
            o->viewport = wp_viewporter_get_viewport(app->viewporter, o->surface);
        wp_viewport_set_destination(o->viewport, o->logical_w, o->logical_h);
        wl_surface_set_buffer_scale(o->surface, 1);
    } else {
        int iscale = (int)llround(o->scale);
        if (iscale < 1)
            iscale = 1;
        o->buf_w = o->logical_w * iscale;
        o->buf_h = o->logical_h * iscale;
        wl_surface_set_buffer_scale(o->surface, iscale);
    }
    o->px_scale_x = o->logical_w > 0 ? (float)o->buf_w / (float)o->logical_w : 1.0f;
    o->px_scale_y = o->logical_h > 0 ? (float)o->buf_h / (float)o->logical_h : 1.0f;

    for (int i = 0; i < BUFFERS_PER_OUTPUT; i++) {
        int created = create_dmabuf_buffer(app, &o->buffers[i], o->buf_w, o->buf_h);
        if (created < 0)
            created = create_shm_buffer(app, &o->buffers[i], o->buf_w, o->buf_h);
        if (created < 0) {
            destroy_buffers(o);
            return false;
        }
        o->buffer_count++;
    }
    int capacity = MAX_FLAKES + MAX_DEBRIS;
    for (int i = 0; i < o->buffer_count; i++) {
        o->buffers[i].boxes = calloc((size_t)capacity, sizeof(Rect));
        if (!o->buffers[i].boxes) {
            destroy_buffers(o);
            return false;
        }
    }
    o->frame_ready = (o->frame_cb == NULL);
    o->next_frame_ns = 0;
    o->pace_acc = 0.0;
    o->last_sim_ns = 0;
    return true;
}

static Output *create_output(App *app, const MonitorInfo *m, WlOutputGlobal *slot)
{
    if (app->output_count >= MAX_OUTPUTS)
        return NULL;
    Output *o = calloc(1, sizeof(*o));
    if (!o)
        return NULL;
    o->app = app;
    copy_string(o->name, sizeof(o->name), m->name);
    o->wl_global_name = slot->global_name;
    o->wl_output = slot->obj;
    o->logical_x = m->x;
    o->logical_y = m->y;
    o->logical_w = m->width;
    o->logical_h = m->height;
    o->scale = m->scale > 0.1 ? m->scale : 1.0;
    o->frame_ready = false;
    o->next_frame_ns = 0;
    o->pace_acc = 0.0;
    if (slot->refresh_mhz > 0)
        o->refresh_ns = (uint64_t)1000000000000ULL / (uint64_t)slot->refresh_mhz;

    uint64_t seed = ((uint64_t)name_hash(m->name) << 32) | 0x9e3779b9u;
    snow_init(&o->snow, m->width, m->height, app->cfg.count, seed);
    snow_set_depth_layers(&o->snow, app->cfg.depth_layers);
    int capacity = MAX_FLAKES + MAX_DEBRIS;
    int damage_capacity = capacity * 3 + PILE_DAMAGE_MAX;
    o->cur_boxes = calloc((size_t)capacity, sizeof(Rect));
    o->last_boxes = calloc((size_t)capacity, sizeof(Rect));
    o->damage_rects = calloc((size_t)damage_capacity, sizeof(Rect));
    o->damage_capacity = damage_capacity;
    o->cur_sprites = calloc((size_t)capacity, sizeof(*o->cur_sprites));
    if (!o->cur_boxes || !o->last_boxes || !o->damage_rects || !o->cur_sprites) {
        snow_free(&o->snow);
        free(o->cur_boxes);
        free(o->last_boxes);
        free(o->damage_rects);
        free(o->cur_sprites);
        free(o);
        return NULL;
    }
    if (o->snow.count > 0 && app->have_clients) {
        snow_set_clients(&o->snow, app->clients, app->client_count, o->name,
                         o->logical_x, o->logical_y, o->logical_w, o->logical_h,
                         app->cfg.rounding, NULL);
    }

    o->surface = wl_compositor_create_surface(app->compositor);
    if (!o->surface) {
        snow_free(&o->snow);
        free(o->cur_boxes);
        free(o->last_boxes);
        free(o->damage_rects);
        free(o->cur_sprites);
        free(o);
        return NULL;
    }

    if (app->fs_mgr && app->viewporter) {
        o->fractional = wp_fractional_scale_manager_v1_get_fractional_scale(app->fs_mgr, o->surface);
        if (o->fractional)
            wp_fractional_scale_v1_add_listener(o->fractional, &fractional_listener, o);
    }

    o->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell, o->surface, slot->obj, layer_from_config(app->cfg.layer), "mangosnow");
    if (!o->layer_surface) {
        wl_surface_destroy(o->surface);
        snow_free(&o->snow);
        free(o->cur_boxes);
        free(o->last_boxes);
        free(o->damage_rects);
        free(o->cur_sprites);
        free(o);
        return NULL;
    }
    zwlr_layer_surface_v1_add_listener(o->layer_surface, &layer_listener, o);
    zwlr_layer_surface_v1_set_size(o->layer_surface, (uint32_t)m->width, (uint32_t)m->height);
    zwlr_layer_surface_v1_set_anchor(o->layer_surface,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(o->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(o->layer_surface,
                                                      ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);

    struct wl_region *empty = wl_compositor_create_region(app->compositor);
    if (empty) {
        wl_surface_set_input_region(o->surface, empty);
        wl_region_destroy(empty);
    }
    wl_surface_commit(o->surface);

    app->outputs[app->output_count++] = o;
    return o;
}

/* ---------- mango IPC clients / fullscreen ---------- */


static WlOutputGlobal *find_wl_output_by_name(App *app, const char *name)
{
    for (int i = 0; i < app->wl_output_count; i++) {
        WlOutputGlobal *s = &app->wl_outputs[i];
        if (s->used && !s->removed && s->obj && s->has_name && strcmp(s->name, name) == 0)
            return s;
    }
    return NULL;
}

Output *find_output_by_name(App *app, const char *name)
{
    for (int i = 0; i < app->output_count; i++) {
        if (strcmp(app->outputs[i]->name, name) == 0)
            return app->outputs[i];
    }
    return NULL;
}


int wayland_reconcile_outputs(App *app)
{
    MonitorInfo monitors[MAX_OUTPUTS];
    int monitor_count = 0;
    if (ipc_fetch_monitors(monitors, MAX_OUTPUTS, &monitor_count) < 0) {
        fprintf(stderr, "mangosnow: failed to query monitors from mango IPC\n");
        return -1;
    }

    bool mon_has_waybar[MAX_OUTPUTS];
    memset(mon_has_waybar, 0, sizeof(mon_has_waybar));
    if (app->bar_cfg.valid) {
        for (int i = 0; i < monitor_count && i < MAX_OUTPUTS; i++) {
            bool present = false;
            if (ipc_fetch_layer_present(monitors[i].name, "waybar", &present) == 0)
                mon_has_waybar[i] = present;
        }
    }

    for (int i = 0; i < app->wl_output_count; i++) {
        WlOutputGlobal *slot = &app->wl_outputs[i];
        if (slot->used && slot->removed) {
            for (int j = 0; j < app->output_count; j++) {
                if (app->outputs[j]->wl_output == slot->obj)
                    app->outputs[j]->wl_output_removed = true;
            }
        }
    }

    for (int i = app->output_count - 1; i >= 0; i--) {
        Output *o = app->outputs[i];
        bool drop = o->wl_output_removed || o->close_requested;
        const MonitorInfo *m = NULL;
        int mon_idx = -1;
        for (int j = 0; j < monitor_count; j++) {
            if (strcmp(monitors[j].name, o->name) == 0) {
                m = &monitors[j];
                mon_idx = j;
                break;
            }
        }
        if (!m) {
            drop = true;
        } else if (m->x != o->logical_x || m->y != o->logical_y ||
                   m->width != o->logical_w || m->height != o->logical_h) {
            drop = true;
        }
        if (!drop && mon_idx >= 0)
            o->has_bar = mon_has_waybar[mon_idx];
        if (!drop) {
            WlOutputGlobal *slot = find_wl_output_by_name(app, o->name);
            if (!slot || slot->obj != o->wl_output)
                drop = true;
        }
        if (drop)
            destroy_output(app, o);
    }

    for (int i = 0; i < app->wl_output_count; i++) {
        WlOutputGlobal *slot = &app->wl_outputs[i];
        if (slot->used && slot->removed) {
            if (slot->obj) {
                if (slot->version >= 3)
                    wl_output_release(slot->obj);
                else
                    wl_output_destroy(slot->obj);
            }
            slot->obj = NULL;
            slot->used = false;
            slot->removed = false;
        }
    }

    for (int i = 0; i < monitor_count; i++) {
        MonitorInfo *m = &monitors[i];
        if (find_output_by_name(app, m->name))
            continue;
        WlOutputGlobal *slot = find_wl_output_by_name(app, m->name);
        if (!slot)
            continue;
        Output *o = create_output(app, m, slot);
        if (o) {
            o->has_bar = mon_has_waybar[i];
            if (app->debug && app->bar_cfg.valid) {
                BarInfo bar;
                if (output_bar_info(app, o, &bar)) {
                    fprintf(stderr, "mangosnow: bar on %s at %d,%d %dx%d\n",
                            o->name, bar.x, bar.y, bar.width, bar.height);
                }
            }
            if (app->debug) {
                fprintf(stderr, "mangosnow: output %s %dx%d at %d,%d scale %.4f\n",
                        o->name, o->logical_w, o->logical_h, o->logical_x, o->logical_y, o->scale);
            }
        } else {
            fprintf(stderr, "mangosnow: failed to create layer surface for %s\n", m->name);
        }
    }
    update_fullscreen(app);
    if (app->have_clients)
        refresh_snow_clients(app);
    return 0;
}
