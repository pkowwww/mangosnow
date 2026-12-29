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
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>
#include <gbm.h>
#include <drm_fourcc.h>
#include <xf86drm.h>

#include "fractional-scale-v1-protocol.h"
#include "linux-dmabuf-unstable-v1-protocol.h"
#include "viewporter-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

typedef struct {
    dev_t main_device;
    bool have_main_device;
} DmabufFeedback;

static void feedback_done(void *data,
                          struct zwp_linux_dmabuf_feedback_v1 *feedback)
{
    (void)data;
    (void)feedback;
}

static void feedback_format_table(void *data,
                                  struct zwp_linux_dmabuf_feedback_v1 *feedback,
                                  int32_t fd, uint32_t size)
{
    (void)data;
    (void)feedback;
    (void)size;
    close(fd);
}

static void feedback_main_device(void *data,
                                 struct zwp_linux_dmabuf_feedback_v1 *feedback,
                                 struct wl_array *device)
{
    (void)feedback;
    DmabufFeedback *result = data;
    if (device->size != sizeof(result->main_device))
        return;
    memcpy(&result->main_device, device->data, sizeof(result->main_device));
    result->have_main_device = true;
}

static void feedback_tranche_done(void *data,
                                  struct zwp_linux_dmabuf_feedback_v1 *feedback)
{
    (void)data;
    (void)feedback;
}

static void feedback_tranche_target_device(
    void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback,
    struct wl_array *device)
{
    (void)data;
    (void)feedback;
    (void)device;
}

static void feedback_tranche_formats(void *data,
                                     struct zwp_linux_dmabuf_feedback_v1 *feedback,
                                     struct wl_array *indices)
{
    (void)data;
    (void)feedback;
    (void)indices;
}

static void feedback_tranche_flags(void *data,
                                   struct zwp_linux_dmabuf_feedback_v1 *feedback,
                                   uint32_t flags)
{
    (void)data;
    (void)feedback;
    (void)flags;
}

static const struct zwp_linux_dmabuf_feedback_v1_listener feedback_listener = {
    .done = feedback_done,
    .format_table = feedback_format_table,
    .main_device = feedback_main_device,
    .tranche_done = feedback_tranche_done,
    .tranche_target_device = feedback_tranche_target_device,
    .tranche_formats = feedback_tranche_formats,
    .tranche_flags = feedback_tranche_flags,
};

static int open_feedback_device(dev_t device_id)
{
    drmDevicePtr device = NULL;
    if (drmGetDeviceFromDevId(device_id, 0, &device) != 0 || !device)
        return -1;

    const char *path = NULL;
    if (device->available_nodes & (1 << DRM_NODE_RENDER))
        path = device->nodes[DRM_NODE_RENDER];
    else if (device->available_nodes & (1 << DRM_NODE_PRIMARY))
        path = device->nodes[DRM_NODE_PRIMARY];
    int fd = path ? open(path, O_RDWR | O_CLOEXEC) : -1;
    drmFreeDevice(&device);
    return fd;
}

static int init_gbm_from_feedback(App *app)
{
    if (!app->dmabuf || app->dmabuf_version < 4)
        return -1;

    struct zwp_linux_dmabuf_feedback_v1 *feedback =
        zwp_linux_dmabuf_v1_get_default_feedback(app->dmabuf);
    if (!feedback)
        return -1;

    DmabufFeedback result = {0};
    int rc = zwp_linux_dmabuf_feedback_v1_add_listener(feedback, &feedback_listener, &result);
    if (rc < 0) {
        zwp_linux_dmabuf_feedback_v1_destroy(feedback);
        return -1;
    }
    if (wl_display_roundtrip(app->display) < 0) {
        zwp_linux_dmabuf_feedback_v1_destroy(feedback);
        return -1;
    }
    zwp_linux_dmabuf_feedback_v1_destroy(feedback);
    if (!result.have_main_device)
        return -1;

    int fd = open_feedback_device(result.main_device);
    if (fd < 0)
        return -1;
    app->gbm = gbm_create_device(fd);
    if (!app->gbm) {
        close(fd);
        return -1;
    }
    app->gbm_fd = fd;
    return 0;
}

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
        if (init_gbm_from_feedback(app) < 0)
            fprintf(stderr, "mangosnow: GBM unavailable from linux-dmabuf feedback, using fallback buffers\n");
    }

    ClientInfo initial[MAX_CLIENTS];
    int client_count = 0;
    if (ipc_fetch_clients(initial, MAX_CLIENTS, &client_count) == 0)
        apply_clients(app, initial, client_count);
    return 0;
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
