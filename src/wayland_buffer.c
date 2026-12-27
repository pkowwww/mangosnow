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
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>
#include <gbm.h>
#include <drm_fourcc.h>
#include <linux/udmabuf.h>

#include "fractional-scale-v1-protocol.h"
#include "linux-dmabuf-unstable-v1-protocol.h"
#include "viewporter-protocol.h"
#include "wlr-layer-shell-unstable-v1-protocol.h"

void destroy_buffers(Output *o)
{
    for (int i = 0; i < o->buffer_count; i++) {
        Buffer *b = &o->buffers[i];
        if (b->wl) {
            wl_buffer_destroy(b->wl);
            b->wl = NULL;
        }
        if (b->bo) {
            if (b->dmabuf)
                gbm_bo_unmap(b->bo, b->map_data);
            gbm_bo_destroy(b->bo);
            b->bo = NULL;
            b->map_data = NULL;
            b->dmabuf = NULL;
            free(b->pixels);
            b->pixels = NULL;
        } else if (b->pixels && b->size > 0) {
            munmap(b->pixels, b->size);
            b->pixels = NULL;
        }
        free(b->boxes);
        b->boxes = NULL;
        b->size = 0;
        b->busy = false;
        b->full_dirty = false;
    }
    o->buffer_count = 0;
}


static void buffer_release(void *data, struct wl_buffer *wl_buffer)
{
    (void)wl_buffer;
    Buffer *b = data;
    b->busy = false;
}

static const struct wl_buffer_listener buffer_listener = {
    .release = buffer_release,
};

int create_shm_buffer(App *app, Buffer *b, int width, int height)
{
    size_t stride = (size_t)width * 4u;
    size_t size = stride * (size_t)height;
    int fd = memfd_create("mangosnow", MFD_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "mangosnow: memfd_create: %s\n", strerror(errno));
        return -1;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        fprintf(stderr, "mangosnow: ftruncate: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (data == MAP_FAILED) {
        fprintf(stderr, "mangosnow: mmap: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
    if (!pool) {
        munmap(data, size);
        close(fd);
        return -1;
    }
    struct wl_buffer *wl = wl_shm_pool_create_buffer(pool, 0, width, height, (int32_t)stride,
                                                     WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    if (!wl) {
        munmap(data, size);
        return -1;
    }

    memset(data, 0, size);
    memset(b, 0, sizeof(*b));
    b->wl = wl;
    b->pixels = data;
    b->size = size;
    b->width = width;
    b->height = height;
    b->stride = (int)stride;
    b->busy = false;
    b->full_dirty = true;
    b->boxes = NULL;
    wl_buffer_add_listener(wl, &buffer_listener, b);
    return 0;
}

/* A udmabuf backed by a sealed memfd maps into the client as ordinary
 * cacheable memory, so the software rasteriser can blend directly into the
 * scan-out dmabuf without a shadow buffer or a per-frame copy. */
static int create_udmabuf_buffer(App *app, Buffer *b, int width, int height)
{
    if (!app->dmabuf)
        return -1;
    size_t stride = (size_t)width * 4u;
    size_t size = stride * (size_t)height;
    /* udmabuf wants a page-aligned size, otherwise odd resolutions fall back
     * to the slower gbm shadow path. The extra tail is never scanned out. */
    long page = sysconf(_SC_PAGESIZE);
    size_t map_size = size;
    if (page > 1) {
        size_t p = (size_t)page;
        map_size = (size + p - 1u) & ~(p - 1u);
    }
    int memfd = memfd_create("mangosnow", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (memfd < 0)
        return -1;
    if (ftruncate(memfd, (off_t)map_size) < 0) {
        close(memfd);
        return -1;
    }
    if (fcntl(memfd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) < 0) {
        close(memfd);
        return -1;
    }
    void *map = mmap(NULL, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, memfd, 0);
    if (map == MAP_FAILED) {
        close(memfd);
        return -1;
    }
    memset(map, 0, map_size);

    int udev = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    if (udev < 0) {
        munmap(map, map_size);
        close(memfd);
        return -1;
    }
    struct udmabuf_create create = {
        .memfd = (uint32_t)memfd,
        .flags = UDMABUF_FLAGS_CLOEXEC,
        .offset = 0,
        .size = map_size,
    };
    int fd = ioctl(udev, UDMABUF_CREATE, &create);
    close(udev);
    close(memfd);
    if (fd < 0) {
        munmap(map, map_size);
        return -1;
    }

    struct zwp_linux_buffer_params_v1 *params =
        zwp_linux_dmabuf_v1_create_params(app->dmabuf);
    if (!params) {
        close(fd);
        munmap(map, map_size);
        return -1;
    }
    zwp_linux_buffer_params_v1_add(params, fd, 0, 0, (uint32_t)stride, 0, 0);
    struct wl_buffer *wl = zwp_linux_buffer_params_v1_create_immed(
        params, width, height, DRM_FORMAT_ARGB8888, 0);
    zwp_linux_buffer_params_v1_destroy(params);
    close(fd);
    if (!wl) {
        munmap(map, map_size);
        return -1;
    }

    memset(b, 0, sizeof(*b));
    b->wl = wl;
    b->pixels = map;
    b->size = map_size;
    b->width = width;
    b->height = height;
    b->stride = (int)stride;
    b->busy = false;
    b->full_dirty = true;
    b->boxes = NULL;
    wl_buffer_add_listener(wl, &buffer_listener, b);
    return 0;
}

static int create_gbm_buffer(App *app, Buffer *b, int width, int height)
{
    if (!app->gbm)
        return -1;
    struct gbm_bo *bo = gbm_bo_create(app->gbm, (uint32_t)width, (uint32_t)height,
                                      DRM_FORMAT_ARGB8888,
                                      GBM_BO_USE_LINEAR | GBM_BO_USE_WRITE);
    if (!bo) {
        fprintf(stderr, "mangosnow: gbm_bo_create failed\n");
        return -1;
    }
    uint32_t map_stride = 0;
    void *map_data = NULL;
    void *map = gbm_bo_map(bo, 0, 0, (uint32_t)width, (uint32_t)height,
                           GBM_BO_TRANSFER_WRITE, &map_stride, &map_data);
    if (!map) {
        fprintf(stderr, "mangosnow: gbm_bo_map failed\n");
        gbm_bo_destroy(bo);
        return -1;
    }
    int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        fprintf(stderr, "mangosnow: gbm_bo_get_fd failed\n");
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }
    uint32_t format = gbm_bo_get_format(bo);
    uint32_t bo_stride = gbm_bo_get_stride_for_plane(bo, 0);
    uint32_t offset = gbm_bo_get_offset(bo, 0);
    uint64_t modifier = gbm_bo_get_modifier(bo);
    if (bo_stride == 0)
        bo_stride = map_stride;
    struct zwp_linux_buffer_params_v1 *params =
        zwp_linux_dmabuf_v1_create_params(app->dmabuf);
    if (!params) {
        close(fd);
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }
    zwp_linux_buffer_params_v1_add(params, fd, 0, offset, bo_stride,
                                   (uint32_t)(modifier >> 32),
                                   (uint32_t)(modifier & 0xffffffffu));
    struct wl_buffer *wl = zwp_linux_buffer_params_v1_create_immed(
        params, width, height, format, 0);
    zwp_linux_buffer_params_v1_destroy(params);
    close(fd);
    if (!wl) {
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }

    /* Software blending needs cacheable memory for read-modify-write, while
     * the dmabuf mapping is write-combined. Render into a shadow buffer and
     * copy only the damaged rects into the linear mapping. */
    size_t stride = (size_t)width * 4u;
    size_t size = stride * (size_t)height;
    uint32_t *shadow = calloc(1, size);
    if (!shadow) {
        wl_buffer_destroy(wl);
        gbm_bo_unmap(bo, map_data);
        gbm_bo_destroy(bo);
        return -1;
    }
    memset(map, 0, (size_t)map_stride * (size_t)height);
    memset(b, 0, sizeof(*b));
    b->wl = wl;
    b->bo = bo;
    b->map_data = map_data;
    b->dmabuf = map;
    b->dmabuf_stride = (int)map_stride;
    b->pixels = shadow;
    b->size = size;
    b->width = width;
    b->height = height;
    b->stride = (int)stride;
    b->busy = false;
    b->full_dirty = true;
    b->boxes = NULL;
    wl_buffer_add_listener(wl, &buffer_listener, b);
    return 0;
}

int create_dmabuf_buffer(App *app, Buffer *b, int width, int height)
{
    if (!app->dmabuf)
        return -1;
    /* Prefer a GBM dmabuf: it lives in device memory, so the compositor can
     * sample it directly. On NVIDIA, udmabuf system-memory buffers force the
     * compositor through an expensive upload path and raise its CPU usage by
     * ~15%. Keep udmabuf as a fallback when GBM is unavailable. */
    if (create_gbm_buffer(app, b, width, height) == 0)
        return 0;
    return create_udmabuf_buffer(app, b, width, height);
}

