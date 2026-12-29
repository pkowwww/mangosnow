#include "mangosnow.h"
#include "wayland_internal.h"
#include "test_util.h"

void output_tick(App *app, Output *output, uint64_t now)
{
    (void)app;
    (void)output;
    (void)now;
}

void clients_req_fail(App *app, uint64_t now)
{
    (void)app;
    (void)now;
}

void cursor_req_fail(App *app, uint64_t now)
{
    (void)app;
    (void)now;
}

static void test_inactive_watch_retry_is_timed(void)
{
    App app = {0};
    app.clients_req.fd = -1;
    app.cursor_req.fd = -1;
    app.watch_fd = -1;
    app.next_watch_retry_ns = 1100000000ULL;
    TEST_CHECK_INT(compute_timeout_ms(&app, 1000000000ULL), 100);
    TEST_CHECK_INT(compute_timeout_ms(&app, 1100000000ULL), 0);
}

static void test_connected_inactive_watch_can_wait(void)
{
    App app = {0};
    app.clients_req.fd = -1;
    app.cursor_req.fd = -1;
    app.watch_fd = 42;
    TEST_CHECK_INT(compute_timeout_ms(&app, 1000000000ULL), -1);
}

int main(void)
{
    test_inactive_watch_retry_is_timed();
    test_connected_inactive_watch_can_wait();
    return test_summary("test_wayland_loop");
}
