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
    (void)wl_output;
    (void)width;
    (void)height;
    WlOutputGlobal *slot = data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) && refresh > 0)
        slot->refresh_mhz = refresh;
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
        if (v >= 2 && !app->dmabuf) {
            app->dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, v);
            if (app->dmabuf)
                app->dmabuf_version = v;
        }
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

const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};
