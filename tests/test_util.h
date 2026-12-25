#ifndef MANGOSNOW_TEST_UTIL_H
#define MANGOSNOW_TEST_UTIL_H

#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int test_failures = 0;
static int test_checks = 0;

#define TEST_CHECK(cond)                                                        \
    do {                                                                        \
        test_checks++;                                                          \
        if (!(cond)) {                                                          \
            test_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
        }                                                                       \
    } while (0)

#define TEST_CHECK_INT(actual, expected)                                        \
    do {                                                                        \
        long long test_actual_ = (long long)(actual);                           \
        long long test_expected_ = (long long)(expected);                       \
        test_checks++;                                                          \
        if (test_actual_ != test_expected_) {                                   \
            test_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s == %lld, expected %s == %lld\n",    \
                    __FILE__, __LINE__, #actual, test_actual_, #expected,       \
                    test_expected_);                                            \
        }                                                                       \
    } while (0)

#define TEST_CHECK_STR(actual, expected)                                        \
    do {                                                                        \
        const char *test_actual_ = (actual);                                    \
        const char *test_expected_ = (expected);                                \
        test_checks++;                                                          \
        if (!test_actual_ || !test_expected_ ||                                 \
            strcmp(test_actual_, test_expected_) != 0) {                        \
            test_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s == \"%s\", expected \"%s\"\n",      \
                    __FILE__, __LINE__, #actual,                                \
                    test_actual_ ? test_actual_ : "(null)",                     \
                    test_expected_ ? test_expected_ : "(null)");                \
        }                                                                       \
    } while (0)

#define TEST_CHECK_NEAR(actual, expected, eps)                                  \
    do {                                                                        \
        double test_actual_ = (double)(actual);                                 \
        double test_expected_ = (double)(expected);                             \
        double test_eps_ = (double)(eps);                                       \
        test_checks++;                                                          \
        if (!(fabs(test_actual_ - test_expected_) <= test_eps_)) {              \
            test_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s == %.9g, expected %.9g (+/- %.9g)\n", \
                    __FILE__, __LINE__, #actual, test_actual_, test_expected_,  \
                    test_eps_);                                                 \
        }                                                                       \
    } while (0)

static inline int test_summary(const char *name)
{
    if (test_failures > 0) {
        fprintf(stderr, "%s: %d/%d checks failed\n", name, test_failures, test_checks);
        return 1;
    }
    printf("%s: %d checks passed\n", name, test_checks);
    return 0;
}

static inline bool test_write_file(const char *path, const char *content)
{
    FILE *file = fopen(path, "wb");
    if (!file)
        return false;
    size_t len = strlen(content);
    size_t written = fwrite(content, 1, len, file);
    int closed = fclose(file);
    return written == len && closed == 0;
}

static inline bool test_make_dir(const char *path)
{
    return mkdir(path, 0700) == 0 || errno == EEXIST;
}

static inline void test_remove_dir(const char *path)
{
    DIR *dir = opendir(path);
    if (dir) {
        struct dirent *entry;
        char child[4096];
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
                continue;
            int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
            if (n > 0 && (size_t)n < sizeof(child))
                unlink(child);
        }
        closedir(dir);
    }
    rmdir(path);
}

#endif /* MANGOSNOW_TEST_UTIL_H */
