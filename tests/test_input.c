#include "mangosnow.h"
#include "test_util.h"

#include <fcntl.h>
#include <linux/input.h>
#include <stdarg.h>
#include <sys/ioctl.h>

enum {
    KEY_BITS_PER_WORD = 8 * sizeof(unsigned long),
    KEY_WORDS = (KEY_MAX + KEY_BITS_PER_WORD) / KEY_BITS_PER_WORD,
};

static unsigned long reported_keys[KEY_WORDS];

int __wrap_ioctl(int fd, unsigned long request, ...);

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    (void)fd;
    va_list args;
    va_start(args, request);
    void *arg = va_arg(args, void *);
    va_end(args);
    if (request != EVIOCGKEY(sizeof(reported_keys))) {
        errno = EINVAL;
        return -1;
    }
    memcpy(arg, reported_keys, sizeof(reported_keys));
    return 0;
}

static void set_reported_key(unsigned int code, bool down)
{
    unsigned int word = code / KEY_BITS_PER_WORD;
    unsigned int bit = code % KEY_BITS_PER_WORD;
    if (down)
        reported_keys[word] |= 1UL << bit;
    else
        reported_keys[word] &= ~(1UL << bit);
}

static void append_event(struct input_event *events, size_t *count,
                         uint16_t type, uint16_t code, int32_t value)
{
    events[*count].type = type;
    events[*count].code = code;
    events[*count].value = value;
    (*count)++;
}

static int run_sync_events(App *app, int *write_fd)
{
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0)
        return -1;
    if (fcntl(pipe_fds[0], F_SETFL, O_NONBLOCK) < 0) {
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return -1;
    }
    app->input_dev_count = 1;
    app->input_devs[0].fd = pipe_fds[0];
    *write_fd = pipe_fds[1];
    return 0;
}

static void test_dropped_release_resyncs_keys(void)
{
    App app = {0};
    int write_fd = -1;
    TEST_CHECK_INT(run_sync_events(&app, &write_fd), 0);
    if (write_fd < 0)
        return;

    InputDevice *dev = &app.input_devs[0];
    dev->keys[BTN_LEFT / 64] |= UINT64_C(1) << (BTN_LEFT % 64);
    dev->keys[KEY_LEFTMETA / 64] |= UINT64_C(1) << (KEY_LEFTMETA % 64);
    app.input_left_down = true;
    app.input_meta_down = true;
    memset(reported_keys, 0, sizeof(reported_keys));

    struct input_event events[3] = {0};
    size_t count = 0;
    append_event(events, &count, EV_SYN, SYN_DROPPED, 0);
    append_event(events, &count, EV_KEY, KEY_LEFTMETA, 1);
    append_event(events, &count, EV_SYN, SYN_REPORT, 0);
    TEST_CHECK_INT(write(write_fd, events, count * sizeof(events[0])),
                   count * (ssize_t)sizeof(events[0]));
    int result = input_read_device(&app, 0);
    TEST_CHECK((result & INPUT_EVENT_POINTER_RELEASE) != 0);
    TEST_CHECK((result & INPUT_EVENT_DRAG_RELEASE) != 0);
    TEST_CHECK(!app.input_left_down);
    TEST_CHECK(!app.input_meta_down);
    TEST_CHECK(!dev->sync_lost);

    close(write_fd);
    input_close(&app);
}

static void test_dropped_press_resyncs_keys(void)
{
    App app = {0};
    int write_fd = -1;
    TEST_CHECK_INT(run_sync_events(&app, &write_fd), 0);
    if (write_fd < 0)
        return;

    set_reported_key(BTN_LEFT, true);
    set_reported_key(KEY_RIGHTMETA, true);
    struct input_event events[2] = {0};
    size_t count = 0;
    append_event(events, &count, EV_SYN, SYN_DROPPED, 0);
    append_event(events, &count, EV_SYN, SYN_REPORT, 0);
    TEST_CHECK_INT(write(write_fd, events, count * sizeof(events[0])),
                   count * (ssize_t)sizeof(events[0]));
    int result = input_read_device(&app, 0);
    TEST_CHECK((result & INPUT_EVENT_POINTER_PRESS) != 0);
    TEST_CHECK((result & INPUT_EVENT_DRAG_PRESS) != 0);
    TEST_CHECK(app.input_left_down);
    TEST_CHECK(app.input_meta_down);

    close(write_fd);
    input_close(&app);
}

int main(void)
{
    test_dropped_release_resyncs_keys();
    test_dropped_press_resyncs_keys();
    return test_summary("test_input");
}
