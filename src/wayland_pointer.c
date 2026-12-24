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

static void drag_on_cursor(App *app, uint64_t now);
static void apply_cursor_sample(App *app, uint64_t now, float x, float y, const char *monitor);

static uint64_t cursor_poll_interval(const App *app, uint64_t now)
{
    if (app->drag.mouse_down || app->drag.release_pending ||
        (app->input_left_down && !app->input_meta_down) || now < app->motion_until_ns)
        return 16000000ULL;
    return 33000000ULL;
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

void pointer_input_press(App *app, uint64_t now)
{
    if (app->input_meta_down)
        return;
    refresh_cursor_now(app, now);
    app->next_poll_ns = 0;
}

void drag_input_press(App *app, uint64_t now)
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

void drag_input_release(App *app, uint64_t now)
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

void drag_on_clients(App *app, uint64_t now)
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

void cursor_req_fail(App *app, uint64_t now)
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

void poll_cursor(App *app, uint64_t now)
{
    if (now < app->next_cursor_ns || app->cursor_req.fd >= 0)
        return;
    if (!ipc_async_start(&app->cursor_req, "get cursorpos")) {
        app->next_cursor_ns = now + 100000000ULL;
        return;
    }
    app->next_cursor_ns = now + cursor_poll_interval(app, now);
}

void cursor_req_step(App *app, short revents, uint64_t now)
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
