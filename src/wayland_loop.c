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

void output_tick(App *app, Output *o, uint64_t now)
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
        o->pace_acc = 0.0;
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
    if (!render_commit(o, now) && !o->frame_cb)
        o->next_frame_ns = now + 2000000ULL;
}

bool any_output_active(const App *app)
{
    for (int i = 0; i < app->output_count; i++) {
        const Output *o = app->outputs[i];
        if (o->configured && !o->close_requested && output_is_active(o))
            return true;
    }
    return false;
}

void check_ipc_timeouts(App *app, uint64_t now)
{
    if (app->clients_req.fd >= 0 &&
        now - app->clients_req.started_ns >= IPC_CLIENTS_TIMEOUT_NS)
        clients_req_fail(app, now);
    if (app->cursor_req.fd >= 0 &&
        now - app->cursor_req.started_ns >= IPC_CURSOR_TIMEOUT_NS)
        cursor_req_fail(app, now);
}
