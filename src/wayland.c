#include "mangosnow.h"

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

static void copy_string(char *dst, size_t cap, const char *src)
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

static void destroy_buffers(Output *o)
{
    for (int i = 0; i < o->buffer_count; i++) {
        Buffer *b = &o->buffers[i];
        if (b->wl) {
            wl_buffer_destroy(b->wl);
            b->wl = NULL;
        }
        if (b->bo) {
            if (b->dmabuf)
                gbm_bo_unmap(b->bo, b->map_data);
            gbm_bo_destroy(b->bo);
            b->bo = NULL;
            b->map_data = NULL;
            b->dmabuf = NULL;
            free(b->pixels);
            b->pixels = NULL;
        } else if (b->pixels && b->size > 0) {
            munmap(b->pixels, b->size);
            b->pixels = NULL;
        }
        free(b->boxes);
        b->boxes = NULL;
        b->size = 0;
        b->busy = false;
        b->full_dirty = false;
    }
    o->buffer_count = 0;
}

static void destroy_output(App *app, Output *o)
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

static void buffer_release(void *data, struct wl_buffer *wl_buffer)
{
    (void)wl_buffer;
    Buffer *b = data;
    b->busy = false;
}

static const struct wl_buffer_listener buffer_listener = {
    .release = buffer_release,
};

static int create_shm_buffer(App *app, Buffer *b, int width, int height)
{
    size_t stride = (size_t)width * 4u;
    size_t size = stride * (size_t)height;
    int fd = memfd_create("mangosnow", MFD_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "mangosnow: memfd_create: %s\n", strerror(errno));
        return -1;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        fprintf(stderr, "mangosnow: ftruncate: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        fprintf(stderr, "mangosnow: mmap: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
    if (!pool) {
        munmap(data, size);
        close(fd);
        return -1;
    }
    struct wl_buffer *wl = wl_shm_pool_create_buffer(pool, 0, width, height, (int32_t)stride,
                                                     WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    if (!wl) {
        munmap(data, size);
        return -1;
    }

    memset(data, 0, size);
    memset(b, 0, sizeof(*b));
    b->wl = wl;
    b->pixels = data;
    b->size = size;
    b->width = width;
    b->height = height;
    b->stride = (int)stride;
    b->busy = false;
    b->full_dirty = true;
    b->boxes = NULL;
    wl_buffer_add_listener(wl, &buffer_listener, b);
    return 0;
}

static int create_dmabuf_buffer(App *app, Buffer *b, int width, int height)
{
    if (!app->dmabuf || !app->gbm)
        return -1;
    struct gbm_bo *bo = gbm_bo_create(app->gbm, (uint32_t)width, (uint32_t)height,
                                      DRM_FORMAT_ARGB8888,
                                      GBM_BO_USE_LINEAR | GBM_BO_USE_WRITE);
    if (!bo) {
        fprintf(stderr, "mangosnow: gbm_bo_create failed\n");
        return -1;
    }
    uint32_t map_stride = 0;
    void *map_data = NULL;
    void *map = gbm_bo_map(bo, 0, 0, (uint32_t)width, (uint32_t)height,
                           GBM_BO_TRANSFER_WRITE, &map_stride, &map_data);
    if (!map) {
        fprintf(stderr, "mangosnow: gbm_bo_map failed\n");
        gbm_bo_destroy(bo);
        return -1;
    }
    int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        fprintf(stderr, "mangosnow: gbm_bo_get_fd failed\n");
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }
    uint32_t format = gbm_bo_get_format(bo);
    uint32_t bo_stride = gbm_bo_get_stride_for_plane(bo, 0);
    uint32_t offset = gbm_bo_get_offset(bo, 0);
    uint64_t modifier = gbm_bo_get_modifier(bo);
    if (bo_stride == 0)
        bo_stride = map_stride;
    struct zwp_linux_buffer_params_v1 *params =
        zwp_linux_dmabuf_v1_create_params(app->dmabuf);
    if (!params) {
        close(fd);
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }
    zwp_linux_buffer_params_v1_add(params, fd, 0, offset, bo_stride,
                                   (uint32_t)(modifier >> 32),
                                   (uint32_t)(modifier & 0xffffffffu));
    struct wl_buffer *wl = zwp_linux_buffer_params_v1_create_immed(
        params, width, height, format, 0);
    zwp_linux_buffer_params_v1_destroy(params);
    close(fd);
    if (!wl) {
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }

    size_t stride = (size_t)width * 4u;
    size_t size = stride * (size_t)height;
    uint32_t *shadow = calloc(1, size);
    if (!shadow) {
        wl_buffer_destroy(wl);
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }
    memset(map, 0, (size_t)map_stride * (size_t)height);
    memset(b, 0, sizeof(*b));
    b->wl = wl;
    b->bo = bo;
    b->map_data = map_data;
    b->dmabuf = map;
    b->dmabuf_stride = (int)map_stride;
    b->pixels = shadow;
    b->size = size;
    b->width = width;
    b->height = height;
    b->stride = (int)stride;
    b->busy = false;
    b->full_dirty = true;
    b->boxes = NULL;
    wl_buffer_add_listener(wl, &buffer_listener, b);
    return 0;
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

static bool output_prepare_buffers(Output *o)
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

    uint64_t seed = ((uint64_t)name_hash(m->name) << 32) | 0x9e3779b9u;
    snow_init(&o->snow, m->width, m->height, app->cfg.count, seed);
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

static void update_fullscreen(App *app)
{
    for (int i = 0; i < app->output_count; i++) {
        Output *o = app->outputs[i];
        bool fs = false;
        int64_t mon_area = (int64_t)o->logical_w * (int64_t)o->logical_h;
        for (int j = 0; j < app->client_count; j++) {
            const ClientInfo *c = &app->clients[j];
            if (!c->fullscreen || !c->visible || c->minimized)
                continue;
            if (strcmp(c->monitor, o->name) != 0)
                continue;
            int64_t x0 = c->x > o->logical_x ? c->x : o->logical_x;
            int64_t y0 = c->y > o->logical_y ? c->y : o->logical_y;
            int64_t x1 = c->x + c->width;
            int64_t y1 = c->y + c->height;
            int64_t ox1 = (int64_t)o->logical_x + o->logical_w;
            int64_t oy1 = (int64_t)o->logical_y + o->logical_h;
            if (x1 > ox1)
                x1 = ox1;
            if (y1 > oy1)
                y1 = oy1;
            int64_t iw = x1 - x0;
            int64_t ih = y1 - y0;
            if (iw <= 0 || ih <= 0 || mon_area <= 0)
                continue;
            if (iw * ih * 10 >= mon_area * 9) {
                fs = true;
                break;
            }
        }
        if (o->fullscreen != fs) {
            o->fullscreen = fs;
            if (app->debug)
                fprintf(stderr, "mangosnow: output %s fullscreen %s\n", o->name, fs ? "on" : "off");
        }
    }
}

static int client_layer_rank(const ClientInfo *c)
{
    if (c->overlay)
        return 4;
    if (c->fullscreen)
        return 3;
    if (c->floating)
        return 2;
    if (c->maximized)
        return 1;
    return 0;
}

/* Mango IPC does not expose stacking order, so approximate it from scene
 * layers plus focus recency. Ascending order = bottom to top. */
static int client_order_cmp(const void *a, const void *b)
{
    const ClientInfo *ca = a;
    const ClientInfo *cb = b;
    int la = client_layer_rank(ca);
    int lb = client_layer_rank(cb);
    if (la != lb)
        return la < lb ? -1 : 1;
    if (ca->z_stamp != cb->z_stamp)
        return ca->z_stamp < cb->z_stamp ? -1 : 1;
    if (ca->id != cb->id)
        return ca->id < cb->id ? -1 : 1;
    return 0;
}

static const ClientInfo *find_client_by_id(const App *app, int id)
{
    for (int i = 0; i < app->client_count; i++) {
        if (app->clients[i].id == id)
            return &app->clients[i];
    }
    return NULL;
}

static void drag_on_clients(App *app, uint64_t now);
static void drag_on_cursor(App *app, uint64_t now);
static void drag_input_press(App *app, uint64_t now);
static void drag_input_release(App *app, uint64_t now);
static void apply_cursor_sample(App *app, uint64_t now, float x, float y, const char *monitor);
static Output *find_output_by_name(App *app, const char *name);

static bool output_bar_info(const App *app, const Output *o, BarInfo *bar)
{
    const BarConfig *bc = &app->bar_cfg;
    if (!o->has_bar || !bc->valid || bc->height <= 0 ||
        o->logical_w <= 0 || o->logical_h <= 0)
        return false;

    int available = o->logical_w - bc->margin_left - bc->margin_right;
    if (available < 1)
        available = o->logical_w;
    int width = bc->width > 0 ? bc->width : available;
    if (width > o->logical_w)
        width = o->logical_w;
    if (width <= 0)
        return false;
    int x = bc->margin_left + (available - width) / 2;
    if (x < 0)
        x = 0;
    if (x + width > o->logical_w)
        x = o->logical_w - width;

    int height = bc->height > o->logical_h ? o->logical_h : bc->height;
    int y = bc->bottom ? o->logical_h - bc->margin_bottom - height : bc->margin_top;
    if (y < 0)
        y = 0;
    if (y + height > o->logical_h)
        y = o->logical_h - height;

    bar->x = x;
    bar->y = y;
    bar->width = width;
    bar->height = height;
    return true;
}

void refresh_snow_clients(App *app)
{
    if (!app->have_clients)
        return;
    ClientInfo eff[MAX_CLIENTS];
    int count = app->client_count;
    if (count < 0)
        count = 0;
    if (count > MAX_CLIENTS)
        count = MAX_CLIENTS;
    if (count > 0)
        memcpy(eff, app->clients, (size_t)count * sizeof(ClientInfo));

    DragState *d = &app->drag;
    if ((d->started || d->release_pending) && d->client_id > 0) {
        int idx = -1;
        for (int i = 0; i < count; i++) {
            if (eff[i].id == d->client_id) {
                idx = i;
                break;
            }
        }
        if (idx >= 0) {
            ClientInfo dragged = eff[idx];
            dragged.x = d->card_x;
            dragged.y = d->card_y;
            dragged.width = d->card_w;
            dragged.height = d->card_h;
            dragged.visible = true;
            dragged.minimized = false;
            dragged.fullscreen = false;
            dragged.maximized = false;
            dragged.floating = true;
            dragged.overlay = true;
            dragged.focused = true;
            dragged.z_stamp = UINT64_MAX;
            if (idx != count - 1)
                memmove(&eff[idx], &eff[idx + 1],
                        (size_t)(count - idx - 1) * sizeof(ClientInfo));
            eff[count - 1] = dragged;
        }
    }

    for (int i = 0; i < app->output_count; i++) {
        Output *o = app->outputs[i];
        if (o->snow.count > 0) {
            BarInfo bar;
            const BarInfo *bar_ptr = output_bar_info(app, o, &bar) ? &bar : NULL;
            snow_set_clients(&o->snow, eff, count, o->name, o->logical_x,
                             o->logical_y, o->logical_w, o->logical_h,
                             app->cfg.rounding, bar_ptr);
        }
    }
}

static void apply_clients(App *app, const ClientInfo *clients, int count)
{
    if (count < 0)
        count = 0;
    if (count > MAX_CLIENTS)
        count = MAX_CLIENTS;

    ClientInfo next[MAX_CLIENTS];
    if (count > 0)
        memcpy(next, clients, (size_t)count * sizeof(ClientInfo));

    bool geometry_changed = false;
    int focused_index = -1;
    for (int i = 0; i < count; i++) {
        next[i].z_stamp = 0;
        const ClientInfo *old = find_client_by_id(app, next[i].id);
        if (old) {
            next[i].z_stamp = old->z_stamp;
            if (next[i].visible && old->visible &&
                (next[i].x != old->x || next[i].y != old->y ||
                 next[i].width != old->width || next[i].height != old->height)) {
                geometry_changed = true;
            }
        }
        if (next[i].focused && focused_index < 0)
            focused_index = i;
    }

    /* New clients start on top of their scene layer (ipc arrays list newer
     * entries first), then the focused client is lifted above its layer. */
    for (int i = count - 1; i >= 0; i--) {
        if (next[i].z_stamp == 0)
            next[i].z_stamp = ++app->focus_clock;
    }
    if (focused_index >= 0) {
        int focused_id = next[focused_index].id;
        if (focused_id != app->last_focused_id) {
            next[focused_index].z_stamp = ++app->focus_clock;
            app->last_focused_id = focused_id;
        }
    } else {
        app->last_focused_id = 0;
    }

    if (count > 1)
        qsort(next, (size_t)count, sizeof(ClientInfo), client_order_cmp);
    if (count > 0)
        memcpy(app->clients, next, (size_t)count * sizeof(ClientInfo));
    app->client_count = count;
    app->have_clients = true;
    uint64_t now = monotonic_ns();
    app->last_clients_ns = now;
    if (geometry_changed) {
        app->motion_until_ns = now + 300000000ULL;
        if (app->next_poll_ns > now + 33000000ULL)
            app->next_poll_ns = now + 33000000ULL;
    }
    update_fullscreen(app);
    drag_on_clients(app, now);
    refresh_snow_clients(app);
}

static void watch_disconnect(App *app, uint64_t retry_delay_ns)
{
    if (app->watch_fd >= 0)
        close(app->watch_fd);
    app->watch_fd = -1;
    free(app->watch_buf);
    app->watch_buf = NULL;
    app->watch_len = 0;
    app->watch_cap = 0;
    app->next_watch_retry_ns = monotonic_ns() + retry_delay_ns;
}

static void watch_connect(App *app)
{
    if (app->watch_fd >= 0)
        return;
    int fd = ipc_watch_connect();
    if (fd < 0) {
        app->next_watch_retry_ns = monotonic_ns() + 2000000000ULL;
        return;
    }
    app->watch_fd = fd;
    free(app->watch_buf);
    app->watch_buf = NULL;
    app->watch_len = 0;
    app->watch_cap = 0;
}

static bool watch_ensure_buffer(App *app, size_t need)
{
    if (need <= app->watch_cap)
        return true;
    size_t cap = app->watch_cap ? app->watch_cap : 8192;
    while (cap < need)
        cap *= 2;
    char *next = realloc(app->watch_buf, cap);
    if (!next)
        return false;
    app->watch_buf = next;
    app->watch_cap = cap;
    return true;
}

static void watch_process_lines(App *app)
{
    size_t start = 0;
    for (;;) {
        if (start >= app->watch_len)
            break;
        char *line = app->watch_buf + start;
        size_t remain = app->watch_len - start;
        char *nl = memchr(line, '\n', remain);
        if (!nl)
            break;
        size_t line_len = (size_t)(nl - line);
        *nl = '\0';
        if (line_len > 0) {
            ClientInfo tmp[MAX_CLIENTS];
            int count = 0;
            if (ipc_parse_clients(line, tmp, MAX_CLIENTS, &count) == 0)
                apply_clients(app, tmp, count);
        }
        start = (size_t)(nl - app->watch_buf) + 1;
    }
    if (start > 0) {
        if (start < app->watch_len)
            memmove(app->watch_buf, app->watch_buf + start, app->watch_len - start);
        app->watch_len -= start;
    }
}

static void watch_read(App *app)
{
    for (;;) {
        char chunk[8192];
        ssize_t n = recv(app->watch_fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            watch_disconnect(app, 2000000000ULL);
            return;
        }
        if (n == 0) {
            watch_disconnect(app, 2000000000ULL);
            return;
        }
        if (!watch_ensure_buffer(app, app->watch_len + (size_t)n)) {
            watch_disconnect(app, 2000000000ULL);
            return;
        }
        memcpy(app->watch_buf + app->watch_len, chunk, (size_t)n);
        app->watch_len += (size_t)n;
        watch_process_lines(app);
    }
}

#define IPC_CLIENTS_TIMEOUT_NS 400000000ULL
#define IPC_CURSOR_TIMEOUT_NS 200000000ULL
#define POLL_FAST_NS 33000000ULL
#define POLL_IDLE_NS 200000000ULL

static uint64_t client_poll_interval(const App *app, uint64_t now)
{
    if (app->drag.mouse_down || app->drag.release_pending)
        return 16000000ULL;
    return now < app->motion_until_ns ? POLL_FAST_NS : POLL_IDLE_NS;
}

static uint64_t cursor_poll_interval(const App *app, uint64_t now)
{
    if (app->drag.mouse_down || app->drag.release_pending ||
        (app->input_left_down && !app->input_meta_down) || now < app->motion_until_ns)
        return 16000000ULL;
    return 33000000ULL;
}

static void clients_req_fail(App *app, uint64_t now)
{
    ipc_async_close(&app->clients_req);
    app->next_poll_ns = now + 100000000ULL;
}

static void poll_clients(App *app, uint64_t now)
{
    if (now < app->next_poll_ns || app->clients_req.fd >= 0)
        return;
    if (!ipc_async_start(&app->clients_req, "get all-clients")) {
        app->next_poll_ns = now + 100000000ULL;
        return;
    }
    app->next_poll_ns = now + client_poll_interval(app, now);
}

static void clients_req_step(App *app, short revents, uint64_t now)
{
    if (app->clients_req.fd < 0)
        return;
    if (revents & (POLLIN | POLLOUT)) {
        int rc = ipc_async_step(&app->clients_req);
        if (rc == 1) {
            uint64_t req_started = app->clients_req.started_ns;
            ClientInfo tmp[MAX_CLIENTS];
            int count = 0;
            if (ipc_parse_clients(app->clients_req.buf, tmp, MAX_CLIENTS, &count) == 0)
                apply_clients(app, tmp, count);
            ipc_async_close(&app->clients_req);
            DragState *d = &app->drag;
            if (d->release_pending && d->client_id > 0 &&
                req_started >= d->release_ns + 12000000ULL) {
                if (app->debug)
                    fprintf(stderr, "mangosnow: drag release confirmed client %d\n",
                            d->client_id);
                d->release_pending = false;
                d->client_id = 0;
                refresh_snow_clients(app);
            }
            app->next_poll_ns = now + client_poll_interval(app, now);
            return;
        }
        if (rc < 0) {
            clients_req_fail(app, now);
            return;
        }
    }
    if (revents & (POLLHUP | POLLERR | POLLNVAL))
        clients_req_fail(app, now);
}

static WlOutputGlobal *find_wl_output_by_name(App *app, const char *name)
{
    for (int i = 0; i < app->wl_output_count; i++) {
        WlOutputGlobal *s = &app->wl_outputs[i];
        if (s->used && !s->removed && s->obj && s->has_name && strcmp(s->name, name) == 0)
            return s;
    }
    return NULL;
}

static Output *find_output_by_name(App *app, const char *name)
{
    for (int i = 0; i < app->output_count; i++) {
        if (strcmp(app->outputs[i]->name, name) == 0)
            return app->outputs[i];
    }
    return NULL;
}

static void drag_try_start(App *app, uint64_t now)
{
    DragState *d = &app->drag;
    if (d->started || d->gave_up)
        return;

    ClientInfo fresh[MAX_CLIENTS];
    int n = 0;
    if (ipc_fetch_clients(fresh, MAX_CLIENTS, &n) != 0) {
        if (now - d->press_ns > 600000000ULL)
            d->gave_up = true;
        return;
    }
    apply_clients(app, fresh, n);

    const ClientInfo *focused = NULL;
    for (int i = 0; i < app->client_count; i++) {
        const ClientInfo *c = &app->clients[i];
        if (c->focused && c->visible && !c->minimized) {
            focused = c;
            break;
        }
    }
    if (!focused) {
        if (now - d->press_ns > 250000000ULL)
            d->gave_up = true;
        return;
    }
    if (d->press_x < (float)focused->x ||
        d->press_x >= (float)(focused->x + focused->width) ||
        d->press_y < (float)focused->y ||
        d->press_y >= (float)(focused->y + focused->height)) {
        if (now - d->press_ns > 120000000ULL)
            d->gave_up = true;
        return;
    }

    const ClientInfo *pre = NULL;
    for (int i = 0; i < d->press_client_count; i++) {
        if (d->press_clients[i].id == focused->id) {
            pre = &d->press_clients[i];
            break;
        }
    }
    bool orig_floating = pre ? pre->floating : focused->floating;
    int sx = pre ? pre->x : focused->x;
    int sy = pre ? pre->y : focused->y;
    int sw = pre ? pre->width : focused->width;
    int sh = pre ? pre->height : focused->height;
    if (sw <= 0 || sh <= 0) {
        d->gave_up = true;
        return;
    }

    int card_w = sw;
    int card_h = sh;
    int grab_x;
    int grab_y;
    if (!orig_floating) {
        Output *o = find_output_by_name(app, focused->monitor);
        int max_w = (o && o->logical_w > 2) ? o->logical_w / 2 : sw;
        int max_h = (o && o->logical_h > 2) ? o->logical_h / 2 : sh;
        if (max_w < 1)
            max_w = 1;
        if (max_h < 1)
            max_h = 1;
        double scale = 1.0;
        if (sw > max_w)
            scale = fmin(scale, (double)max_w / (double)sw);
        if (sh > max_h)
            scale = fmin(scale, (double)max_h / (double)sh);
        card_w = (int)lround((double)sw * scale);
        card_h = (int)lround((double)sh * scale);
        if (card_w < 1)
            card_w = 1;
        if (card_h < 1)
            card_h = 1;
        int card_x0 = (int)lround((double)d->press_x) - card_w / 2;
        int card_y0 = (int)lround((double)d->press_y) - card_h / 2;
        grab_x = (int)((double)d->press_x - (double)card_x0);
        grab_y = (int)((double)d->press_y - (double)card_y0);
    } else {
        grab_x = (int)((double)d->press_x - (double)sx);
        grab_y = (int)((double)d->press_y - (double)sy);
    }

    d->client_id = focused->id;
    d->grab_x = grab_x;
    d->grab_y = grab_y;
    d->card_w = card_w;
    d->card_h = card_h;
    d->old_x = sx;
    d->old_y = sy;
    d->old_w = sw;
    d->old_h = sh;
    d->card_x = (int)lround((double)app->cursor_x) - d->grab_x;
    d->card_y = (int)lround((double)app->cursor_y) - d->grab_y;
    d->started = true;
    d->release_pending = false;
    d->gave_up = false;
    if (app->debug)
        fprintf(stderr, "mangosnow: drag begin client %d %s card %d,%d %dx%d\n",
                d->client_id, orig_floating ? "floating" : "tiled",
                d->card_x, d->card_y, d->card_w, d->card_h);
    refresh_snow_clients(app);
}

static void drag_on_cursor(App *app, uint64_t now)
{
    DragState *d = &app->drag;
    if (d->release_pending)
        return;
    if (!d->mouse_down)
        return;
    if (d->started) {
        int nx = (int)lround((double)app->cursor_x) - d->grab_x;
        int ny = (int)lround((double)app->cursor_y) - d->grab_y;
        if (nx != d->card_x || ny != d->card_y) {
            d->card_x = nx;
            d->card_y = ny;
            if (app->debug)
                fprintf(stderr, "mangosnow: drag card %d,%d\n", d->card_x, d->card_y);
            refresh_snow_clients(app);
        }
        return;
    }
    if (d->gave_up)
        return;
    float dx = app->cursor_x - d->press_x;
    float dy = app->cursor_y - d->press_y;
    bool moved = dx <= -1.0f || dx >= 1.0f || dy <= -1.0f || dy >= 1.0f;
    if (!moved && now - d->press_ns < 12000000ULL)
        return;
    drag_try_start(app, now);
}

static void refresh_cursor_now(App *app, uint64_t now)
{
    ipc_async_close(&app->cursor_req);
    float x = app->cursor_x;
    float y = app->cursor_y;
    char monitor[64];
    copy_string(monitor, sizeof(monitor), app->cursor_monitor);
    if (ipc_fetch_cursor(&x, &y, monitor, sizeof(monitor)) == 0)
        apply_cursor_sample(app, now, x, y, monitor);
    app->next_cursor_ns = 0;
    app->motion_until_ns = now + 600000000ULL;
}

static void pointer_input_press(App *app, uint64_t now)
{
    if (app->input_meta_down)
        return;
    refresh_cursor_now(app, now);
    app->next_poll_ns = 0;
}

static void drag_input_press(App *app, uint64_t now)
{
    DragState *d = &app->drag;
    if (d->mouse_down)
        return;
    d->press_client_count = app->client_count;
    if (d->press_client_count > 0) {
        memcpy(d->press_clients, app->clients,
               (size_t)d->press_client_count * sizeof(ClientInfo));
    }
    d->release_pending = false;
    d->started = false;
    d->gave_up = false;
    d->client_id = 0;
    d->mouse_down = false;
    refresh_snow_clients(app);

    refresh_cursor_now(app, now);
    d->press_x = app->cursor_x;
    d->press_y = app->cursor_y;
    d->mouse_down = true;
    d->press_ns = now;
    app->next_poll_ns = 0;
    if (app->debug)
        fprintf(stderr, "mangosnow: grab press at %.1f,%.1f\n", d->press_x, d->press_y);
}

static void drag_input_release(App *app, uint64_t now)
{
    DragState *d = &app->drag;
    if (!d->mouse_down)
        return;
    d->mouse_down = false;
    if (d->started) {
        d->started = false;
        d->release_pending = true;
        d->release_ns = now;
        d->release_deadline_ns = now + 120000000ULL;
        app->next_poll_ns = now + 8000000ULL;
        app->next_cursor_ns = now + 16000000ULL;
        app->motion_until_ns = now + 150000000ULL;
        if (app->debug)
            fprintf(stderr, "mangosnow: drag release pending client %d\n", d->client_id);
    } else {
        d->release_pending = false;
        d->client_id = 0;
        d->gave_up = false;
    }
}

static void drag_on_clients(App *app, uint64_t now)
{
    DragState *d = &app->drag;
    if (!d->release_pending)
        return;
    const ClientInfo *c = find_client_by_id(app, d->client_id);
    if (!c) {
        if (app->debug)
            fprintf(stderr, "mangosnow: drag client %d gone\n", d->client_id);
        d->release_pending = false;
        d->client_id = 0;
        return;
    }
    bool moved = c->x != d->old_x || c->y != d->old_y ||
                 c->width != d->old_w || c->height != d->old_h;
    bool card_match = c->x == d->card_x && c->y == d->card_y &&
                      c->width == d->card_w && c->height == d->card_h;
    if (moved || card_match || now >= d->release_deadline_ns) {
        if (app->debug) {
            fprintf(stderr,
                    "mangosnow: drag release client %d card %d,%d %dx%d final %d,%d %dx%d\n",
                    d->client_id, d->card_x, d->card_y, d->card_w, d->card_h,
                    c->x, c->y, c->width, c->height);
        }
        d->release_pending = false;
        d->client_id = 0;
        return;
    }
    app->motion_until_ns = now + 150000000ULL;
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

/* ---------- wl_output listener ---------- */

static void wl_output_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y,
                               int32_t physical_width, int32_t physical_height, int32_t subpixel,
                               const char *make, const char *model, int32_t transform)
{
    (void)data;
    (void)wl_output;
    (void)x;
    (void)y;
    (void)physical_width;
    (void)physical_height;
    (void)subpixel;
    (void)make;
    (void)model;
    (void)transform;
}

static void wl_output_mode(void *data, struct wl_output *wl_output, uint32_t flags,
                           int32_t width, int32_t height, int32_t refresh)
{
    (void)data;
    (void)wl_output;
    (void)flags;
    (void)width;
    (void)height;
    (void)refresh;
}

static void wl_output_done(void *data, struct wl_output *wl_output)
{
    (void)wl_output;
    WlOutputGlobal *slot = data;
    slot->done = true;
    App *app = slot->app;
    if (app)
        app->need_reconcile = true;
}

static void wl_output_scale(void *data, struct wl_output *wl_output, int32_t factor)
{
    (void)data;
    (void)wl_output;
    (void)factor;
}

static void wl_output_name(void *data, struct wl_output *wl_output, const char *name)
{
    (void)wl_output;
    WlOutputGlobal *slot = data;
    if (!name)
        name = "";
    bool changed = !slot->has_name || strcmp(slot->name, name) != 0;
    copy_string(slot->name, sizeof(slot->name), name);
    slot->has_name = true;
    if (changed && slot->app)
        slot->app->need_reconcile = true;
}

static void wl_output_description(void *data, struct wl_output *wl_output, const char *description)
{
    (void)data;
    (void)wl_output;
    (void)description;
}

static const struct wl_output_listener output_listener = {
    .geometry = wl_output_geometry,
    .mode = wl_output_mode,
    .done = wl_output_done,
    .scale = wl_output_scale,
    .name = wl_output_name,
    .description = wl_output_description,
};

/* ---------- registry listener ---------- */

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                            const char *interface, uint32_t version)
{
    App *app = data;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        app->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, v);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, zwp_linux_dmabuf_v1_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        if (v >= 2 && !app->dmabuf)
            app->dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, v);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        app->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, v);
    } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        app->fs_mgr = wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
        app->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        WlOutputGlobal *slot = NULL;
        for (int i = 0; i < app->wl_output_count; i++) {
            if (!app->wl_outputs[i].used) {
                slot = &app->wl_outputs[i];
                break;
            }
        }
        if (!slot) {
            if (app->wl_output_count >= (int)(sizeof(app->wl_outputs) / sizeof(app->wl_outputs[0])))
                return;
            slot = &app->wl_outputs[app->wl_output_count++];
        }
        memset(slot, 0, sizeof(*slot));
        slot->app = app;
        slot->global_name = name;
        uint32_t v = version < 4 ? version : 4;
        slot->version = v;
        slot->used = true;
        slot->obj = wl_registry_bind(registry, name, &wl_output_interface, v);
        if (slot->obj)
            wl_output_add_listener(slot->obj, &output_listener, slot);
        app->need_reconcile = true;
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)registry;
    App *app = data;
    for (int i = 0; i < app->wl_output_count; i++) {
        WlOutputGlobal *slot = &app->wl_outputs[i];
        if (slot->used && slot->global_name == name && !slot->removed) {
            slot->removed = true;
            app->need_reconcile = true;
            break;
        }
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

int wayland_init(App *app)
{
    ipc_async_init(&app->clients_req);
    ipc_async_init(&app->cursor_req);
    app->gbm_fd = -1;
    app->display = wl_display_connect(NULL);
    if (!app->display) {
        fprintf(stderr, "mangosnow: cannot connect to Wayland display\n");
        return -1;
    }
    app->started_ns = monotonic_ns();
    app->registry = wl_display_get_registry(app->display);
    if (!app->registry) {
        fprintf(stderr, "mangosnow: wl_display_get_registry failed\n");
        return -1;
    }
    wl_registry_add_listener(app->registry, &registry_listener, app);
    if (wl_display_roundtrip(app->display) < 0) {
        fprintf(stderr, "mangosnow: Wayland roundtrip failed\n");
        return -1;
    }
    if (wl_display_roundtrip(app->display) < 0) {
        fprintf(stderr, "mangosnow: Wayland roundtrip failed\n");
        return -1;
    }
    if (!app->compositor || !app->shm || !app->layer_shell) {
        fprintf(stderr, "mangosnow: compositor lacks wl_compositor, wl_shm or wlr-layer-shell\n");
        return -1;
    }
    if (!app->fs_mgr || !app->viewporter)
        fprintf(stderr, "mangosnow: fractional-scale/viewporter not available, using integer scale\n");
    if (app->dmabuf) {
        int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (fd < 0)
            fd = open("/dev/dri/card1", O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            app->gbm = gbm_create_device(fd);
            if (app->gbm)
                app->gbm_fd = fd;
            else
                close(fd);
        }
        if (!app->gbm)
            fprintf(stderr, "mangosnow: GBM unavailable, falling back to wl_shm\n");
    }

    ClientInfo initial[MAX_CLIENTS];
    int client_count = 0;
    if (ipc_fetch_clients(initial, MAX_CLIENTS, &client_count) == 0)
        apply_clients(app, initial, client_count);
    return 0;
}

static bool output_is_active(const Output *o)
{
    return o->app->cfg.count > 0 && !o->fullscreen;
}

static void output_tick(App *app, Output *o, uint64_t now)
{
    if (!o->configured || o->close_requested)
        return;

    bool active = output_is_active(o);
    if (!active) {
        if (o->was_active) {
            if (render_commit_transparent(o)) {
                o->was_active = false;
                o->last_sim_ns = 0;
                o->accum = 0.0;
            }
        }
        return;
    }

    if (o->buffer_count == 0 || o->need_realloc) {
        if (!output_prepare_buffers(o))
            return;
    }
    if (!o->was_active) {
        o->was_active = true;
        o->last_sim_ns = now;
        o->accum = 0.0;
        o->next_frame_ns = 0;
        render_mark_all_dirty(o);
    }

    if (o->frame_cb || !o->frame_ready)
        return;
    if (now < o->next_frame_ns)
        return;

    bool cursor_ok = app->cursor_valid && strcmp(app->cursor_monitor, o->name) == 0;
    if (cursor_ok) {
        snow_set_cursor(&o->snow, true, app->cursor_x - (float)o->logical_x,
                        app->cursor_y - (float)o->logical_y, app->cursor_vx, app->cursor_vy);
    } else {
        snow_set_cursor(&o->snow, false, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    snow_set_pointer(&o->snow, app->input_left_down, app->input_meta_down);

    uint64_t fps = app->cfg.fps > 0 ? (uint64_t)app->cfg.fps : 60u;
    uint64_t period = 1000000000ULL / fps;

    double elapsed = o->last_sim_ns ? (double)(now - o->last_sim_ns) / 1e9 : 0.0;
    if (elapsed > 0.25)
        elapsed = 0.25;
    o->last_sim_ns = now;
    o->accum += elapsed;
    while (o->accum >= FIXED_DT) {
        snow_step(&o->snow, &app->cfg, (float)FIXED_DT, o->sim_time);
        o->accum -= FIXED_DT;
        o->sim_time += FIXED_DT;
        if (o->accum < 0.0)
            o->accum = 0.0;
    }

    render_sync_piles(o);
    if (render_commit(o, now)) {
        o->next_frame_ns = now + period;
    } else if (!o->frame_cb) {
        o->next_frame_ns = now + 2000000ULL;
    }
}

static bool any_output_active(const App *app)
{
    for (int i = 0; i < app->output_count; i++) {
        const Output *o = app->outputs[i];
        if (o->configured && !o->close_requested && output_is_active(o))
            return true;
    }
    return false;
}

static int timeout_delay_ms(uint64_t due_ns, uint64_t now_ns)
{
    if (due_ns <= now_ns)
        return 0;
    uint64_t diff = due_ns - now_ns;
    uint64_t ms = (diff + 999999ULL) / 1000000ULL;
    if (ms < 1)
        ms = 1;
    if (ms > (uint64_t)INT_MAX)
        ms = (uint64_t)INT_MAX;
    return (int)ms;
}

static int compute_timeout_ms(App *app, uint64_t now)
{
    int64_t best = -1;
    bool active_any = false;
    for (int i = 0; i < app->output_count; i++) {
        Output *o = app->outputs[i];
        if (!o->configured || o->close_requested)
            continue;
        if (!output_is_active(o))
            continue;
        active_any = true;
        if (o->buffer_count == 0 || o->need_realloc) {
            if (best < 0 || best > 50)
                best = 50;
            continue;
        }
        if (o->frame_cb || !o->frame_ready)
            continue;
        int64_t delay = timeout_delay_ms(o->next_frame_ns, now);
        if (best < 0 || delay < best)
            best = delay;
    }
    if (!active_any && app->clients_req.fd < 0 && app->cursor_req.fd < 0) {
        /* Fullscreen or no snow: rely only on Wayland/IPC events, no timers. */
        return -1;
    }
    if (app->clients_req.fd >= 0) {
        int64_t delay = timeout_delay_ms(app->clients_req.started_ns +
                                             IPC_CLIENTS_TIMEOUT_NS, now);
        if (best < 0 || delay < best)
            best = delay;
    } else if (active_any) {
        int64_t delay = timeout_delay_ms(app->next_poll_ns, now);
        if (best < 0 || delay < best)
            best = delay;
    }
    if (app->cursor_req.fd >= 0) {
        int64_t delay = timeout_delay_ms(app->cursor_req.started_ns +
                                             IPC_CURSOR_TIMEOUT_NS, now);
        if (best < 0 || delay < best)
            best = delay;
    } else if (active_any && app->next_cursor_ns > 0) {
        int64_t delay = timeout_delay_ms(app->next_cursor_ns, now);
        if (best < 0 || delay < best)
            best = delay;
    }
    if (active_any && app->next_monitor_ns > 0) {
        int64_t delay = timeout_delay_ms(app->next_monitor_ns, now);
        if (best < 0 || delay < best)
            best = delay;
    }
    if (active_any && app->next_input_scan_ns > 0) {
        int64_t delay = timeout_delay_ms(app->next_input_scan_ns, now);
        if (best < 0 || delay < best)
            best = delay;
    }
    if (active_any && app->watch_fd < 0) {
        int64_t retry_delay = timeout_delay_ms(app->next_watch_retry_ns, now);
        if (best < 0 || retry_delay < best)
            best = retry_delay;
    }
    if (best > INT_MAX)
        best = INT_MAX;
    return (int)best;
}

static void cursor_req_fail(App *app, uint64_t now)
{
    ipc_async_close(&app->cursor_req);
    if (app->cursor_last_ns && now - app->cursor_last_ns > 1000000000ULL)
        app->cursor_valid = false;
    app->next_cursor_ns = now + 100000000ULL;
}

static void apply_cursor_sample(App *app, uint64_t now, float x, float y, const char *monitor)
{
    float dx = x - app->cursor_x;
    float dy = y - app->cursor_y;
    if (app->cursor_valid && dx * dx + dy * dy > 1.0f)
        app->motion_until_ns = now + 250000000ULL;
    bool had = app->cursor_valid && app->cursor_last_ns > 0 &&
               now - app->cursor_last_ns <= 250000000ULL;
    if (had) {
        double dt = (double)(now - app->cursor_last_ns) / 1e9;
        if (dt < 0.001)
            dt = 0.001;
        float nvx = 0.0f;
        float nvy = 0.0f;
        if (dx * dx + dy * dy < 3000.0f * 3000.0f) {
            nvx = dx / (float)dt;
            nvy = dy / (float)dt;
        }
        if (nvx > 5000.0f)
            nvx = 5000.0f;
        else if (nvx < -5000.0f)
            nvx = -5000.0f;
        if (nvy > 5000.0f)
            nvy = 5000.0f;
        else if (nvy < -5000.0f)
            nvy = -5000.0f;
        app->cursor_vx = app->cursor_vx * 0.35f + nvx * 0.65f;
        app->cursor_vy = app->cursor_vy * 0.35f + nvy * 0.65f;
    } else {
        app->cursor_vx = 0.0f;
        app->cursor_vy = 0.0f;
    }
    app->cursor_x = x;
    app->cursor_y = y;
    copy_string(app->cursor_monitor, sizeof(app->cursor_monitor), monitor);
    app->cursor_valid = true;
    app->cursor_last_ns = now;
    drag_on_cursor(app, now);
}

static void poll_cursor(App *app, uint64_t now)
{
    if (now < app->next_cursor_ns || app->cursor_req.fd >= 0)
        return;
    if (!ipc_async_start(&app->cursor_req, "get cursorpos")) {
        app->next_cursor_ns = now + 100000000ULL;
        return;
    }
    app->next_cursor_ns = now + cursor_poll_interval(app, now);
}

static void cursor_req_step(App *app, short revents, uint64_t now)
{
    if (app->cursor_req.fd < 0)
        return;
    if (revents & (POLLIN | POLLOUT)) {
        int rc = ipc_async_step(&app->cursor_req);
        if (rc == 1) {
            float x = 0.0f;
            float y = 0.0f;
            char monitor[64];
            monitor[0] = '\0';
            if (ipc_parse_cursor(app->cursor_req.buf, &x, &y, monitor, sizeof(monitor)) == 0) {
                apply_cursor_sample(app, now, x, y, monitor);
            } else {
                cursor_req_fail(app, now);
                return;
            }
            ipc_async_close(&app->cursor_req);
            app->next_cursor_ns = now + cursor_poll_interval(app, now);
            return;
        }
        if (rc < 0) {
            cursor_req_fail(app, now);
            return;
        }
    }
    if (revents & (POLLHUP | POLLERR | POLLNVAL))
        cursor_req_fail(app, now);
}

static void check_ipc_timeouts(App *app, uint64_t now)
{
    if (app->clients_req.fd >= 0 &&
        now - app->clients_req.started_ns >= IPC_CLIENTS_TIMEOUT_NS)
        clients_req_fail(app, now);
    if (app->cursor_req.fd >= 0 &&
        now - app->cursor_req.started_ns >= IPC_CURSOR_TIMEOUT_NS)
        cursor_req_fail(app, now);
}

void wayland_run(App *app)
{
    app->running = true;
    uint64_t start = monotonic_ns();
    if (app->last_clients_ns == 0)
        app->last_clients_ns = start;
    app->next_poll_ns = start + 200000000ULL;
    app->next_cursor_ns = start;
    app->next_monitor_ns = start + 2000000000ULL;
    app->next_input_scan_ns = start;
    app->cursor_last_ns = 0;
    watch_connect(app);

    while (app->running && !app->stop) {
        if (wl_display_dispatch_pending(app->display) < 0) {
            fprintf(stderr, "mangosnow: Wayland dispatch failed\n");
            break;
        }
        if (app->need_reconcile) {
            app->need_reconcile = false;
            if (wayland_reconcile_outputs(app) < 0)
                app->running = false;
        }

        app_reload_config(app);

        uint64_t now = monotonic_ns();
        check_ipc_timeouts(app, now);
        bool active_any = any_output_active(app);
        if (active_any) {
            if (app->watch_fd < 0 && now >= app->next_watch_retry_ns)
                watch_connect(app);
            if (now >= app->next_input_scan_ns)
                input_scan(app, now);
            poll_clients(app, now);
            poll_cursor(app, now);
            if (now >= app->next_monitor_ns) {
                if (now < app->motion_until_ns) {
                    app->next_monitor_ns = now + 200000000ULL;
                } else {
                    app->next_monitor_ns = now + 2000000000ULL;
                    (void)wayland_reconcile_outputs(app);
                }
            }
        }
        for (int i = 0; i < app->output_count; i++)
            output_tick(app, app->outputs[i], now);

        if (wl_display_flush(app->display) < 0 && errno != EAGAIN) {
            fprintf(stderr, "mangosnow: Wayland flush failed\n");
            break;
        }

        if (wl_display_prepare_read(app->display) != 0) {
            if (wl_display_dispatch_pending(app->display) < 0)
                break;
            continue;
        }
        if (wl_display_flush(app->display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(app->display);
            break;
        }

        struct pollfd pfds[8 + MAX_INPUT_DEVICES];
        memset(pfds, 0, sizeof(pfds));
        pfds[0].fd = wl_display_get_fd(app->display);
        pfds[0].events = POLLIN;
        nfds_t nfds = 1;
        int watch_slot = -1;
        int clients_slot = -1;
        int cursor_slot = -1;
        int input_slot = -1;
        int reload_slot = -1;
        int input_count = 0;
        int input_fds[MAX_INPUT_DEVICES];
        if (app->cfg_watch.fd >= 0) {
            reload_slot = (int)nfds;
            pfds[nfds].fd = app->cfg_watch.fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (app->watch_fd >= 0) {
            watch_slot = (int)nfds;
            pfds[nfds].fd = app->watch_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (app->clients_req.fd >= 0) {
            clients_slot = (int)nfds;
            pfds[nfds].fd = app->clients_req.fd;
            pfds[nfds].events = ipc_async_events(&app->clients_req);
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (app->cursor_req.fd >= 0) {
            cursor_slot = (int)nfds;
            pfds[nfds].fd = app->cursor_req.fd;
            pfds[nfds].events = ipc_async_events(&app->cursor_req);
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (app->input_dev_count > 0) {
            input_slot = (int)nfds;
            for (int i = 0; i < app->input_dev_count; i++) {
                int fd = app->input_devs[i].fd;
                if (fd < 0)
                    continue;
                pfds[nfds].fd = fd;
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                input_fds[input_count++] = fd;
                nfds++;
            }
        }
        now = monotonic_ns();
        int timeout = compute_timeout_ms(app, now);
        int rc = poll(pfds, nfds, timeout);
        if (rc < 0) {
            wl_display_cancel_read(app->display);
            if (errno == EINTR)
                continue;
            break;
        }
        if (rc > 0 && (pfds[0].revents & POLLIN)) {
            if (wl_display_read_events(app->display) < 0) {
                fprintf(stderr, "mangosnow: Wayland read failed\n");
                break;
            }
        } else {
            wl_display_cancel_read(app->display);
        }
        if (rc > 0) {
            uint64_t ev_now = monotonic_ns();
            if (input_slot >= 0) {
                for (int k = 0; k < input_count; k++) {
                    short irev = pfds[input_slot + k].revents;
                    if (!irev)
                        continue;
                    int idx = input_find_fd(app, input_fds[k]);
                    if (idx < 0)
                        continue;
                    int ievents = input_read_device(app, idx);
                    if (ievents & INPUT_EVENT_POINTER_PRESS)
                        pointer_input_press(app, ev_now);
                    if (ievents & INPUT_EVENT_DRAG_PRESS)
                        drag_input_press(app, ev_now);
                    if (ievents & INPUT_EVENT_DRAG_RELEASE)
                        drag_input_release(app, ev_now);
                }
            }
            ev_now = monotonic_ns();
            if (watch_slot >= 0) {
                short wrev = pfds[watch_slot].revents;
                if (wrev & POLLIN)
                    watch_read(app);
                if (app->watch_fd >= 0 && (wrev & (POLLHUP | POLLERR | POLLNVAL)))
                    watch_disconnect(app, 2000000000ULL);
            }
            if (reload_slot >= 0) {
                short rrev = pfds[reload_slot].revents;
                if (rrev & POLLIN) {
                    if (config_watch_consume(&app->cfg_watch))
                        app->reload = 1;
                }
                if (rrev & (POLLERR | POLLNVAL))
                    config_watch_stop(&app->cfg_watch);
            }
            if (clients_slot >= 0)
                clients_req_step(app, pfds[clients_slot].revents, ev_now);
            if (cursor_slot >= 0)
                cursor_req_step(app, pfds[cursor_slot].revents, ev_now);
        }
        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))
            break;
    }
}

void wayland_shutdown(App *app)
{
    input_close(app);
    config_watch_stop(&app->cfg_watch);
    ipc_async_close(&app->clients_req);
    ipc_async_close(&app->cursor_req);
    if (app->watch_fd >= 0 || app->watch_buf)
        watch_disconnect(app, 0);

    while (app->output_count > 0)
        destroy_output(app, app->outputs[app->output_count - 1]);

    for (int i = 0; i < app->wl_output_count; i++) {
        WlOutputGlobal *slot = &app->wl_outputs[i];
        if (slot->used && slot->obj) {
            if (slot->version >= 3)
                wl_output_release(slot->obj);
            else
                wl_output_destroy(slot->obj);
            slot->obj = NULL;
            slot->used = false;
        }
    }
    if (app->gbm) {
        gbm_device_destroy(app->gbm);
        app->gbm = NULL;
    }
    if (app->gbm_fd >= 0) {
        close(app->gbm_fd);
        app->gbm_fd = -1;
    }
    if (app->dmabuf) {
        zwp_linux_dmabuf_v1_destroy(app->dmabuf);
        app->dmabuf = NULL;
    }
    if (app->fs_mgr)
        wp_fractional_scale_manager_v1_destroy(app->fs_mgr);
    if (app->viewporter)
        wp_viewporter_destroy(app->viewporter);
    if (app->layer_shell)
        zwlr_layer_shell_v1_destroy(app->layer_shell);
    if (app->shm)
        wl_shm_destroy(app->shm);
    if (app->compositor)
        wl_compositor_destroy(app->compositor);
    if (app->registry)
        wl_registry_destroy(app->registry);
    if (app->display) {
        wl_display_flush(app->display);
        wl_display_disconnect(app->display);
    }
}
