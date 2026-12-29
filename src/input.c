#include "mangosnow.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(KEY_MAX < INPUT_KEY_WORDS * 64, "input key bitmap is too small");

static bool key_down(const InputDevice *dev, unsigned int code)
{
    return (dev->keys[code / 64] & (UINT64_C(1) << (code % 64))) != 0;
}

static void key_set(InputDevice *dev, unsigned int code, bool down)
{
    uint64_t bit = UINT64_C(1) << (code % 64);
    if (down)
        dev->keys[code / 64] |= bit;
    else
        dev->keys[code / 64] &= ~bit;
}

static int input_recompute(App *app)
{
    bool left = false;
    bool meta = false;
    for (int i = 0; i < app->input_dev_count; i++) {
        const InputDevice *dev = &app->input_devs[i];
        if (key_down(dev, BTN_LEFT))
            left = true;
        if (key_down(dev, KEY_LEFTMETA) || key_down(dev, KEY_RIGHTMETA))
            meta = true;
    }

    int events = 0;
    if (left && !app->input_left_down) {
        events |= INPUT_EVENT_POINTER_PRESS;
        if (meta)
            events |= INPUT_EVENT_DRAG_PRESS;
    }
    if (!left && app->input_left_down) {
        events |= INPUT_EVENT_POINTER_RELEASE;
        events |= INPUT_EVENT_DRAG_RELEASE;
    }
    app->input_left_down = left;
    app->input_meta_down = meta;
    return events;
}

static void input_remove_at(App *app, int index, int *events)
{
    int last = app->input_dev_count - 1;
    if (last < 0 || index < 0 || index > last)
        return;
    if (app->input_devs[index].fd >= 0)
        close(app->input_devs[index].fd);
    if (index != last)
        app->input_devs[index] = app->input_devs[last];
    memset(&app->input_devs[last], 0, sizeof(app->input_devs[last]));
    app->input_devs[last].fd = -1;
    app->input_dev_count--;
    if (events)
        *events |= input_recompute(app);
}

static bool set_zero_mask(int fd, uint32_t type)
{
    uint64_t zero = 0;
    struct input_mask mask = {
        .type = type,
        .codes_size = sizeof(zero),
        .codes_ptr = (uint64_t)(uintptr_t)&zero,
    };
    return ioctl(fd, EVIOCSMASK, &mask) == 0;
}

static bool set_key_mask(int fd)
{
    uint64_t bits[INPUT_KEY_WORDS];
    memset(bits, 0, sizeof(bits));
    unsigned int codes[3] = { BTN_LEFT, KEY_LEFTMETA, KEY_RIGHTMETA };
    for (int i = 0; i < 3; i++) {
        unsigned int code = codes[i];
        bits[code / 64] |= UINT64_C(1) << (code % 64);
    }
    struct input_mask mask = {
        .type = EV_KEY,
        .codes_size = sizeof(bits),
        .codes_ptr = (uint64_t)(uintptr_t)bits,
    };
    return ioctl(fd, EVIOCSMASK, &mask) == 0;
}

static bool kernel_key_down(const unsigned long *keys, unsigned int code)
{
    unsigned int bits_per_word = (unsigned int)(8 * sizeof(unsigned long));
    return (keys[code / bits_per_word] & (1UL << (code % bits_per_word))) != 0;
}

static bool input_sync_device(InputDevice *dev)
{
    enum {
        bits_per_word = 8 * sizeof(unsigned long),
        key_words = (KEY_MAX + bits_per_word) / bits_per_word,
    };
    unsigned long keys[key_words];
    memset(keys, 0, sizeof(keys));
    if (ioctl(dev->fd, EVIOCGKEY(sizeof(keys)), keys) < 0) {
        fprintf(stderr, "mangosnow: cannot resync input device '%s': %s\n",
                dev->path, strerror(errno));
        return false;
    }

    memset(dev->keys, 0, sizeof(dev->keys));
    unsigned int codes[] = { BTN_LEFT, KEY_LEFTMETA, KEY_RIGHTMETA };
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        if (kernel_key_down(keys, codes[i]))
            key_set(dev, codes[i], true);
    }
    return true;
}

static bool input_open_device(App *app, const char *path)
{
    for (int i = 0; i < app->input_dev_count; i++) {
        if (strcmp(app->input_devs[i].path, path) == 0)
            return false;
    }
    if (app->input_dev_count >= MAX_INPUT_DEVICES)
        return false;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    unsigned long ev_bits[4];
    memset(ev_bits, 0, sizeof(ev_bits));
    if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0 ||
        !(ev_bits[EV_KEY / (8 * sizeof(unsigned long))] &
          (1UL << (EV_KEY % (8 * sizeof(unsigned long)))))) {
        close(fd);
        return false;
    }

    uint64_t key_bits[INPUT_KEY_WORDS];
    memset(key_bits, 0, sizeof(key_bits));
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) < 0) {
        close(fd);
        return false;
    }
    bool has_left = (key_bits[BTN_LEFT / 64] & (UINT64_C(1) << (BTN_LEFT % 64))) != 0;
    bool has_meta =
        (key_bits[KEY_LEFTMETA / 64] & (UINT64_C(1) << (KEY_LEFTMETA % 64))) != 0 ||
        (key_bits[KEY_RIGHTMETA / 64] & (UINT64_C(1) << (KEY_RIGHTMETA % 64))) != 0;
    if (!has_left && !has_meta) {
        close(fd);
        return false;
    }

    /* Only button/meta transitions are useful; filtering motion events keeps
     * the input descriptors from waking the process on every mouse move. */
    if (!set_key_mask(fd) || !set_zero_mask(fd, EV_REL) ||
        !set_zero_mask(fd, EV_ABS) || !set_zero_mask(fd, EV_MSC) ||
        !set_zero_mask(fd, EV_SW) || !set_zero_mask(fd, EV_LED) ||
        !set_zero_mask(fd, EV_SND) || !set_zero_mask(fd, EV_FF)) {
        close(fd);
        return false;
    }

    InputDevice *dev = &app->input_devs[app->input_dev_count];
    memset(dev, 0, sizeof(*dev));
    dev->fd = fd;
    snprintf(dev->path, sizeof(dev->path), "%.63s", path);
    app->input_dev_count++;
    if (app->debug) {
        char name[128];
        name[0] = '\0';
        if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) < 0)
            name[0] = '\0';
        fprintf(stderr, "mangosnow: input device %s (%s)\n", path, name);
    }
    return true;
}

static int seen_find(const InputSeen *seen, int count, const char *path)
{
    for (int i = 0; i < count; i++) {
        if (strcmp(seen[i].path, path) == 0)
            return i;
    }
    return -1;
}

void input_scan(App *app, uint64_t now)
{
    app->next_input_scan_ns = now + 5000000000ULL;
    DIR *dir = opendir("/dev/input");
    if (!dir) {
        if (app->debug && !app->input_scan_warned) {
            fprintf(stderr, "mangosnow: cannot open /dev/input, drag tracking disabled\n");
            app->input_scan_warned = true;
        }
        return;
    }
    InputSeen fresh[MAX_INPUT_SEEN];
    int fresh_count = 0;
    struct dirent *ent;
    /* Opening every evdev node on each 5s rescan can stall for tens of
     * milliseconds, so remember nodes that were already rejected and only
     * retry them when the device node changes. */
    while ((ent = readdir(dir)) != NULL) {
        if (strncmp(ent->d_name, "event", 5) != 0)
            continue;
        const char *p = ent->d_name + 5;
        if (*p == '\0')
            continue;
        bool digits = true;
        for (; *p; p++) {
            if (*p < '0' || *p > '9') {
                digits = false;
                break;
            }
        }
        if (!digits)
            continue;
        char path[64];
        snprintf(path, sizeof(path), "/dev/input/%.48s", ent->d_name);
        bool already_open = false;
        for (int i = 0; i < app->input_dev_count; i++) {
            if (strcmp(app->input_devs[i].path, path) == 0) {
                already_open = true;
                break;
            }
        }
        if (already_open)
            continue;
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        uint64_t dev = (uint64_t)st.st_dev;
        uint64_t ino = (uint64_t)st.st_ino;
        uint64_t rdev = (uint64_t)st.st_rdev;
        uint64_t ctime = (uint64_t)st.st_ctim.tv_sec * 1000000000ULL +
                         (uint64_t)st.st_ctim.tv_nsec;
        int seen = seen_find(app->input_seen, app->input_seen_count, path);
        if (seen >= 0 && app->input_seen[seen].dev == dev &&
            app->input_seen[seen].ino == ino &&
            app->input_seen[seen].rdev == rdev &&
            app->input_seen[seen].ctime == ctime) {
            if (fresh_count < MAX_INPUT_SEEN)
                fresh[fresh_count++] = app->input_seen[seen];
            continue;
        }
        if (input_open_device(app, path) ||
            app->input_dev_count >= MAX_INPUT_DEVICES)
            continue;
        if (fresh_count >= MAX_INPUT_SEEN)
            continue;
        InputSeen *e = &fresh[fresh_count++];
        snprintf(e->path, sizeof(e->path), "%.63s", path);
        e->dev = dev;
        e->ino = ino;
        e->rdev = rdev;
        e->ctime = ctime;
    }
    closedir(dir);
    memcpy(app->input_seen, fresh, (size_t)fresh_count * sizeof(fresh[0]));
    app->input_seen_count = fresh_count;
}

int input_read_device(App *app, int index)
{
    int events = 0;
    struct input_event evs[64];
    for (;;) {
        if (index < 0 || index >= app->input_dev_count) {
            input_recompute(app);
            return events;
        }
        int fd = app->input_devs[index].fd;
        ssize_t n = read(fd, evs, sizeof(evs));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            input_remove_at(app, index, &events);
            return events;
        }
        if (n == 0) {
            input_remove_at(app, index, &events);
            return events;
        }
        size_t count = (size_t)n / sizeof(evs[0]);
        for (size_t i = 0; i < count; i++) {
            const struct input_event *ev = &evs[i];
            InputDevice *dev = &app->input_devs[index];
            if (dev->sync_lost) {
                if (ev->type == EV_SYN && ev->code == SYN_REPORT) {
                    dev->sync_lost = false;
                    if (!input_sync_device(dev)) {
                        input_remove_at(app, index, &events);
                        return events;
                    }
                    events |= input_recompute(app);
                }
                continue;
            }
            if (ev->type == EV_SYN && ev->code == SYN_DROPPED) {
                dev->sync_lost = true;
                continue;
            }
            if (ev->type != EV_KEY)
                continue;
            if (ev->code != BTN_LEFT && ev->code != KEY_LEFTMETA &&
                ev->code != KEY_RIGHTMETA)
                continue;
            if (ev->value != 0 && ev->value != 1)
                continue;
            bool was = key_down(dev, ev->code);
            bool down = ev->value == 1;
            if (was == down)
                continue;
            key_set(dev, ev->code, down);
            events |= input_recompute(app);
        }
    }
    return events;
}

int input_find_fd(const App *app, int fd)
{
    for (int i = 0; i < app->input_dev_count; i++) {
        if (app->input_devs[i].fd == fd)
            return i;
    }
    return -1;
}

void input_close(App *app)
{
    for (int i = 0; i < app->input_dev_count; i++) {
        if (app->input_devs[i].fd >= 0)
            close(app->input_devs[i].fd);
        app->input_devs[i].fd = -1;
    }
    app->input_dev_count = 0;
    app->input_left_down = false;
    app->input_meta_down = false;
}
