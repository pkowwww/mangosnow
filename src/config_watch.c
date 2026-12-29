#include "mangosnow.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- config file watcher ------------------------------------------------ */

/* Watches the config file so it can be reloaded without a restart. The file
 * is watched with IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF (write-in-
 * place edits, replacement, removal) and the parent directory with
 * IN_CLOSE_WRITE | IN_MOVED_TO (editors usually save through rename(2),
 * which the file watch cannot see once the old inode is gone). When the file
 * does not exist yet, the directory watch catches its creation. Changes are
 * deduplicated by comparing mtime and size against the last applied state so
 * editor churn does not restart the physics. SIGHUP keeps forcing a reload
 * manually. */

static long long stat_snapshot(const char *path, long long *size_out)
{
    struct stat st;
    if (stat(path, &st) != 0) {
        *size_out = -1;
        return -1;
    }
    *size_out = (long long)st.st_size;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + (long long)st.st_mtim.tv_nsec;
}

static void config_watch_rebuild(ConfigWatch *w)
{
    if (w->fd >= 0) {
        close(w->fd);
        w->fd = -1;
    }
    w->file_wd = -1;
    w->dir_wd = -1;

    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
        return;
    w->fd = fd;

    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", w->path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir)
        *slash = '\0';
    else if (slash)
        dir[1] = '\0';
    else
        snprintf(dir, sizeof(dir), ".");

    struct stat st;
    snprintf(w->watch_name, sizeof(w->watch_name), "%s", w->name);
    while (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        slash = strrchr(dir, '/');
        if (!slash) {
            snprintf(w->watch_name, sizeof(w->watch_name), "%.255s", dir);
            snprintf(dir, sizeof(dir), ".");
            break;
        }
        snprintf(w->watch_name, sizeof(w->watch_name), "%.255s", slash + 1);
        if (slash == dir)
            dir[1] = '\0';
        else
            *slash = '\0';
    }

    w->dir_wd = inotify_add_watch(w->fd, dir,
                                  IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE |
                                      IN_DELETE_SELF | IN_MOVE_SELF);
    if (w->dir_wd < 0)
        fprintf(stderr, "mangosnow: cannot watch the directory of '%s': %s\n",
                w->path, strerror(errno));

    if (stat(w->path, &st) == 0) {
        w->file_wd = inotify_add_watch(w->fd, w->path,
                                       IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF);
        if (w->file_wd < 0)
            fprintf(stderr, "mangosnow: cannot watch '%s': %s\n", w->path, strerror(errno));
    }
}

void config_watch_init(ConfigWatch *w, const char *path)
{
    memset(w, 0, sizeof(*w));
    snprintf(w->path, sizeof(w->path), "%s", path);
    const char *base = strrchr(w->path, '/');
    base = base ? base + 1 : w->path;
    size_t base_len = strlen(base);
    if (base_len >= sizeof(w->name))
        base_len = sizeof(w->name) - 1;
    memcpy(w->name, base, base_len);
    w->name[base_len] = '\0';
    w->fd = -1;
    w->file_wd = -1;
    w->dir_wd = -1;
    config_watch_mark_applied(w);
    config_watch_rebuild(w);
    if (w->fd < 0)
        fprintf(stderr, "mangosnow: inotify unavailable, config hot-reload disabled (SIGHUP still works)\n");
}

/* Drains pending inotify events. Returns true when the file content differs
 * from the last applied snapshot, so the caller can run a reload. */
bool config_watch_consume(ConfigWatch *w)
{
    if (w->fd < 0)
        return false;

    bool changed = false;
    bool structural = false;
    for (;;) {
        union {
            struct inotify_event align;
            char buf[4096];
        } u;
        ssize_t n = read(w->fd, u.buf, sizeof(u.buf));
        if (n <= 0)
            break;
        size_t used = (size_t)n;
        size_t off = 0;
        while (off + sizeof(struct inotify_event) <= used) {
            const struct inotify_event *ev = (const struct inotify_event *)(u.buf + off);
            size_t next = off + sizeof(*ev) + ev->len;
            if (next > used)
                break;
            off = next;
            if (ev->mask & IN_Q_OVERFLOW) {
                changed = true;
                continue;
            }
            if (ev->wd == w->file_wd) {
                if (ev->mask & (IN_CLOSE_WRITE | IN_MOVE_SELF | IN_DELETE_SELF))
                    changed = true;
                if (ev->mask & (IN_MOVE_SELF | IN_DELETE_SELF | IN_IGNORED)) {
                    w->file_wd = -1;
                    structural = true;
                }
            } else if (ev->wd == w->dir_wd) {
                if ((ev->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) && ev->len > 0 &&
                    strcmp(ev->name, w->name) == 0) {
                    changed = true;
                    structural = true;
                } else if ((ev->mask & (IN_CREATE | IN_MOVED_TO)) && ev->len > 0 &&
                           strcmp(ev->name, w->watch_name) == 0) {
                    structural = true;
                } else if (ev->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED)) {
                    structural = true;
                }
            }
        }
        if (n < (ssize_t)sizeof(u.buf))
            break;
    }

    if (structural) {
        config_watch_rebuild(w);
        long long size = 0;
        long long mtime = stat_snapshot(w->path, &size);
        if (mtime != w->mtime_ns || size != w->size)
            changed = true;
    }
    if (!changed)
        return false;
    long long size = 0;
    long long mtime = stat_snapshot(w->path, &size);
    return mtime != w->mtime_ns || size != w->size;
}

void config_watch_mark_applied(ConfigWatch *w)
{
    long long size = 0;
    w->mtime_ns = stat_snapshot(w->path, &size);
    w->size = size;
}

void config_watch_stop(ConfigWatch *w)
{
    if (w->fd >= 0)
        close(w->fd);
    w->fd = -1;
    w->file_wd = -1;
    w->dir_wd = -1;
}
