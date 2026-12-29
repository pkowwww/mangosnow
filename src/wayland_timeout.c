#include "mangosnow.h"
#include "wayland_internal.h"

#include <limits.h>

bool output_is_active(const Output *o)
{
    return o->app->cfg.count > 0 && !o->fullscreen;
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

int compute_timeout_ms(App *app, uint64_t now)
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
    if (!active_any && app->clients_req.fd < 0 && app->cursor_req.fd < 0 &&
        app->watch_fd >= 0) {
        /* Fullscreen or no snow: rely only on Wayland/IPC events. */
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
    if (app->watch_fd < 0) {
        int64_t retry_delay = timeout_delay_ms(app->next_watch_retry_ns, now);
        if (best < 0 || retry_delay < best)
            best = retry_delay;
    }
    if (best > INT_MAX)
        best = INT_MAX;
    return (int)best;
}
