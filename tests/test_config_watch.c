#include "mangosnow.h"
#include "test_util.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static bool wait_for_change(ConfigWatch *w, int timeout_ms)
{
    for (int elapsed = 0; elapsed < timeout_ms; elapsed += 5) {
        if (config_watch_consume(w))
            return true;
        struct timespec ts;
        ts.tv_sec = 0;
        ts.tv_nsec = 5000000L;
        nanosleep(&ts, NULL);
    }
    return false;
}

static void test_existing_file_watch(const char *dir)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/config", dir);
    TEST_CHECK(test_write_file(path, "count = 100\n"));

    ConfigWatch w;
    config_watch_init(&w, path);
    TEST_CHECK_STR(w.path, path);
    TEST_CHECK_STR(w.name, "config");
    if (w.fd < 0) {
        printf("inotify unavailable; skipping watch tests\n");
        return;
    }
    TEST_CHECK(w.file_wd >= 0);
    TEST_CHECK(w.dir_wd >= 0);
    TEST_CHECK(w.mtime_ns >= 0);
    TEST_CHECK_INT(w.size, 12);
    TEST_CHECK(!config_watch_consume(&w));

    TEST_CHECK(test_write_file(path, "count = 2000\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK_INT(w.size, 13);
    TEST_CHECK(!config_watch_consume(&w));

    char replacement[1024];
    snprintf(replacement, sizeof(replacement), "%s/config.new", dir);
    TEST_CHECK(test_write_file(replacement, "count = 12345\n"));
    TEST_CHECK(rename(replacement, path) == 0);
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(w.fd >= 0);
    TEST_CHECK(w.file_wd >= 0);
    TEST_CHECK(w.dir_wd >= 0);
    TEST_CHECK(!config_watch_consume(&w));

    TEST_CHECK(test_write_file(path, "count = 54321\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(!config_watch_consume(&w));

    TEST_CHECK(unlink(path) == 0);
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(w.fd >= 0);
    TEST_CHECK(w.file_wd < 0);
    TEST_CHECK(w.dir_wd >= 0);
    TEST_CHECK(!config_watch_consume(&w));

    TEST_CHECK(test_write_file(path, "count = 7\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(w.file_wd >= 0);
    TEST_CHECK(!config_watch_consume(&w));

    config_watch_stop(&w);
    TEST_CHECK_INT(w.fd, -1);
    TEST_CHECK_INT(w.file_wd, -1);
    TEST_CHECK_INT(w.dir_wd, -1);
    TEST_CHECK(!config_watch_consume(&w));
    config_watch_stop(&w);

    unlink(path);
}

static void test_created_later(const char *dir)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/later", dir);
    unlink(path);

    ConfigWatch w;
    config_watch_init(&w, path);
    TEST_CHECK_STR(w.path, path);
    TEST_CHECK_STR(w.name, "later");
    if (w.fd < 0) {
        printf("inotify unavailable; skipping creation watch test\n");
        return;
    }
    TEST_CHECK(w.file_wd < 0);
    TEST_CHECK(w.dir_wd >= 0);
    TEST_CHECK(w.mtime_ns < 0);
    TEST_CHECK(!config_watch_consume(&w));

    TEST_CHECK(test_write_file(path, "new\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(w.fd >= 0);
    TEST_CHECK(w.file_wd >= 0);
    TEST_CHECK(w.dir_wd >= 0);
    TEST_CHECK(!config_watch_consume(&w));

    TEST_CHECK(test_write_file(path, "new content\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(!config_watch_consume(&w));

    config_watch_stop(&w);
    unlink(path);
}

static void test_created_parent_later(const char *dir)
{
    char parent[512];
    char path[1024];
    snprintf(parent, sizeof(parent), "%s/new-parent", dir);
    snprintf(path, sizeof(path), "%s/config", parent);
    rmdir(parent);

    ConfigWatch w;
    config_watch_init(&w, path);
    TEST_CHECK(w.fd >= 0);
    TEST_CHECK(w.file_wd < 0);
    TEST_CHECK(w.dir_wd >= 0);

    TEST_CHECK(test_make_dir(parent));
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 10000000L };
    nanosleep(&ts, NULL);
    TEST_CHECK(!config_watch_consume(&w));
    TEST_CHECK(w.dir_wd >= 0);
    TEST_CHECK(w.file_wd < 0);

    TEST_CHECK(test_write_file(path, "count = 9\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    config_watch_mark_applied(&w);
    TEST_CHECK(w.file_wd >= 0);
    TEST_CHECK(!config_watch_consume(&w));

    config_watch_stop(&w);
    unlink(path);
    rmdir(parent);
}

static void test_created_parent_and_file_before_poll(const char *dir)
{
    char parent[512];
    char path[1024];
    snprintf(parent, sizeof(parent), "%s/new-parent-before-poll", dir);
    snprintf(path, sizeof(path), "%s/config", parent);
    rmdir(parent);

    ConfigWatch w;
    config_watch_init(&w, path);
    TEST_CHECK(w.fd >= 0);
    TEST_CHECK(test_make_dir(parent));
    TEST_CHECK(test_write_file(path, "count = 11\n"));
    TEST_CHECK(wait_for_change(&w, 2000));
    TEST_CHECK(w.file_wd >= 0);

    config_watch_stop(&w);
    unlink(path);
    rmdir(parent);
}

int main(void)
{
    char dir[] = "/tmp/mangosnow-test-watch-XXXXXX";
    if (!mkdtemp(dir)) {
        fprintf(stderr, "cannot create temp dir\n");
        return 1;
    }

    test_existing_file_watch(dir);
    test_created_later(dir);
    test_created_parent_later(dir);
    test_created_parent_and_file_before_poll(dir);
    test_remove_dir(dir);
    return test_summary("test_config_watch");
}
