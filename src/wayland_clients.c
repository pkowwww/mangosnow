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

/* ---------- mango IPC clients / fullscreen ---------- */

void update_fullscreen(App *app)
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

const ClientInfo *find_client_by_id(const App *app, int id)
{
    for (int i = 0; i < app->client_count; i++) {
        if (app->clients[i].id == id)
            return &app->clients[i];
    }
    return NULL;
}



bool output_bar_info(const App *app, const Output *o, BarInfo *bar)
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

void apply_clients(App *app, const ClientInfo *clients, int count)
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

void watch_disconnect(App *app, uint64_t retry_delay_ns)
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

void watch_connect(App *app)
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

void watch_read(App *app)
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



static uint64_t client_poll_interval(const App *app, uint64_t now)
{
    if (app->drag.mouse_down || app->drag.release_pending)
        return 16000000ULL;
    return now < app->motion_until_ns ? POLL_FAST_NS : POLL_IDLE_NS;
}


void clients_req_fail(App *app, uint64_t now)
{
    ipc_async_close(&app->clients_req);
    app->next_poll_ns = now + 100000000ULL;
}

void poll_clients(App *app, uint64_t now)
{
    if (now < app->next_poll_ns || app->clients_req.fd >= 0)
        return;
    if (!ipc_async_start(&app->clients_req, "get all-clients")) {
        app->next_poll_ns = now + 100000000ULL;
        return;
    }
    app->next_poll_ns = now + client_poll_interval(app, now);
}

void clients_req_step(App *app, short revents, uint64_t now)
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
