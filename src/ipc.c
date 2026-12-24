#include "mangosnow.h"

#include <cjson/cJSON.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int ipc_connect(void)
{
    const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
    if (!path || !*path) {
        fprintf(stderr, "mangosnow: MANGO_INSTANCE_SIGNATURE is not set\n");
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        fprintf(stderr, "mangosnow: IPC socket path is too long\n");
        return -1;
    }
    memcpy(addr.sun_path, path, strlen(path) + 1);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        fprintf(stderr, "mangosnow: socket: %s\n", strerror(errno));
        return -1;
    }
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "mangosnow: cannot connect to mango IPC '%s': %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

static int send_all(int fd, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        data += n;
        len -= (size_t)n;
    }
    return 0;
}

static char *read_line_fd(int fd, int timeout_ms)
{
    size_t cap = 4096;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf)
        return NULL;

    for (;;) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int rc = poll(&pfd, 1, timeout_ms);
        if (rc <= 0) {
            free(buf);
            return NULL;
        }
        if (!(pfd.revents & POLLIN)) {
            free(buf);
            return NULL;
        }
        char chunk[4096];
        ssize_t n = recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            free(buf);
            return NULL;
        }
        if (len + (size_t)n + 1 > cap) {
            while (len + (size_t)n + 1 > cap)
                cap *= 2;
            char *next = realloc(buf, cap);
            if (!next) {
                free(buf);
                return NULL;
            }
            buf = next;
        }
        memcpy(buf + len, chunk, (size_t)n);
        len += (size_t)n;
        char *nl = memchr(buf, '\n', len);
        if (nl) {
            *nl = '\0';
            return buf;
        }
    }
}

static char *ipc_command(const char *command, int timeout_ms)
{
    int fd = ipc_connect();
    if (fd < 0)
        return NULL;

    char *buf = NULL;
    if (send_all(fd, command, strlen(command)) == 0 && send_all(fd, "\n", 1) == 0)
        buf = read_line_fd(fd, timeout_ms);
    close(fd);
    return buf;
}

char *ipc_request(const char *command, int timeout_ms)
{
    return ipc_command(command, timeout_ms);
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!src)
        src = "";
    size_t n = strlen(src);
    if (n >= cap)
        n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool json_bool(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsTrue(item);
}

int ipc_fetch_monitors(MonitorInfo *out, int max_count, int *count)
{
    *count = 0;
    char *line = ipc_request("get all-monitors", 1000);
    if (!line)
        return -1;

    cJSON *root = cJSON_Parse(line);
    free(line);
    if (!root)
        return -1;

    const cJSON *monitors = cJSON_GetObjectItemCaseSensitive(root, "monitors");
    if (!cJSON_IsArray(monitors)) {
        cJSON_Delete(root);
        return -1;
    }

    int n = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, monitors) {
        if (n >= max_count)
            break;
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (!cJSON_IsString(name) || !name->valuestring)
            continue;
        const cJSON *active = cJSON_GetObjectItemCaseSensitive(item, "active");
        if (cJSON_IsBool(active) && !cJSON_IsTrue(active))
            continue;
        const cJSON *x = cJSON_GetObjectItemCaseSensitive(item, "x");
        const cJSON *y = cJSON_GetObjectItemCaseSensitive(item, "y");
        const cJSON *w = cJSON_GetObjectItemCaseSensitive(item, "width");
        const cJSON *h = cJSON_GetObjectItemCaseSensitive(item, "height");
        const cJSON *scale = cJSON_GetObjectItemCaseSensitive(item, "scale");
        if (!cJSON_IsNumber(x) || !cJSON_IsNumber(y) || !cJSON_IsNumber(w) || !cJSON_IsNumber(h))
            continue;
        int width = (int)lround(w->valuedouble);
        int height = (int)lround(h->valuedouble);
        if (width <= 0 || height <= 0)
            continue;

        MonitorInfo *m = &out[n++];
        memset(m, 0, sizeof(*m));
        snprintf(m->name, sizeof(m->name), "%s", name->valuestring);
        m->x = (int)lround(x->valuedouble);
        m->y = (int)lround(y->valuedouble);
        m->width = width;
        m->height = height;
        m->scale = cJSON_IsNumber(scale) && scale->valuedouble > 0.1 ? scale->valuedouble : 1.0;
        m->active = true;
    }

    cJSON_Delete(root);
    *count = n;
    return 0;
}

int ipc_parse_clients(const char *line, ClientInfo *out, int max_count, int *count)
{
    *count = 0;
    cJSON *root = cJSON_Parse(line);
    if (!root)
        return -1;
    const cJSON *clients = cJSON_GetObjectItemCaseSensitive(root, "clients");
    if (!cJSON_IsArray(clients)) {
        cJSON_Delete(root);
        return -1;
    }

    int n = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, clients) {
        if (n >= max_count)
            break;
        if (!cJSON_IsObject(item))
            continue;
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(item, "id");
        const cJSON *x = cJSON_GetObjectItemCaseSensitive(item, "x");
        const cJSON *y = cJSON_GetObjectItemCaseSensitive(item, "y");
        const cJSON *w = cJSON_GetObjectItemCaseSensitive(item, "width");
        const cJSON *h = cJSON_GetObjectItemCaseSensitive(item, "height");
        if (!cJSON_IsNumber(id) || !cJSON_IsNumber(x) || !cJSON_IsNumber(y) ||
            !cJSON_IsNumber(w) || !cJSON_IsNumber(h))
            continue;

        ClientInfo *c = &out[n++];
        memset(c, 0, sizeof(*c));
        c->id = (int)lround(id->valuedouble);
        const cJSON *mon = cJSON_GetObjectItemCaseSensitive(item, "monitor");
        if (cJSON_IsString(mon) && mon->valuestring)
            copy_str(c->monitor, sizeof(c->monitor), mon->valuestring);
        c->x = (int)lround(x->valuedouble);
        c->y = (int)lround(y->valuedouble);
        c->width = (int)lround(w->valuedouble);
        c->height = (int)lround(h->valuedouble);
        c->visible = json_bool(item, "is_visible");
        c->minimized = json_bool(item, "is_minimized");
        c->fullscreen = json_bool(item, "is_fullscreen");
        c->floating = json_bool(item, "is_floating");
        c->maximized = json_bool(item, "is_maximized");
        c->overlay = json_bool(item, "is_overlay");
        c->focused = json_bool(item, "is_focused");
    }

    cJSON_Delete(root);
    *count = n;
    return 0;
}

int ipc_fetch_clients(ClientInfo *out, int max_count, int *count)
{
    *count = 0;
    char *line = ipc_request("get all-clients", 150);
    if (!line)
        return -1;
    int rc = ipc_parse_clients(line, out, max_count, count);
    free(line);
    return rc;
}

int ipc_parse_cursor(const char *line, float *x, float *y, char *monitor, size_t monitor_cap)
{
    cJSON *root = cJSON_Parse(line);
    if (!root)
        return -1;
    const cJSON *jx = cJSON_GetObjectItemCaseSensitive(root, "x");
    const cJSON *jy = cJSON_GetObjectItemCaseSensitive(root, "y");
    if (!cJSON_IsNumber(jx) || !cJSON_IsNumber(jy)) {
        cJSON_Delete(root);
        return -1;
    }
    *x = (float)jx->valuedouble;
    *y = (float)jy->valuedouble;
    if (monitor && monitor_cap > 0) {
        const cJSON *jm = cJSON_GetObjectItemCaseSensitive(root, "monitor");
        if (cJSON_IsString(jm) && jm->valuestring)
            copy_str(monitor, monitor_cap, jm->valuestring);
        else
            monitor[0] = '\0';
    }
    cJSON_Delete(root);
    return 0;
}

int ipc_fetch_cursor(float *x, float *y, char *monitor, size_t monitor_cap)
{
    char *line = ipc_request("get cursorpos", 80);
    if (!line)
        return -1;
    int rc = ipc_parse_cursor(line, x, y, monitor, monitor_cap);
    free(line);
    return rc;
}

int ipc_fetch_layer_present(const char *monitor, const char *name, bool *present)
{
    *present = false;
    char *line = ipc_request("get all-layers", 120);
    if (!line)
        return -1;
    cJSON *root = cJSON_Parse(line);
    free(line);
    if (!root)
        return -1;
    const cJSON *layers = cJSON_GetObjectItemCaseSensitive(root, "layers");
    if (!cJSON_IsArray(layers)) {
        cJSON_Delete(root);
        return -1;
    }
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, layers) {
        const cJSON *jm = cJSON_GetObjectItemCaseSensitive(item, "monitor");
        const cJSON *jn = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (cJSON_IsString(jm) && jm->valuestring &&
            cJSON_IsString(jn) && jn->valuestring &&
            strcmp(jm->valuestring, monitor) == 0 &&
            strcmp(jn->valuestring, name) == 0) {
            *present = true;
            break;
        }
    }
    cJSON_Delete(root);
    return 0;
}

int ipc_watch_connect(void)
{
    int fd = ipc_connect();
    if (fd < 0)
        return -1;
    const char *command = "watch all-clients\n";
    if (send_all(fd, command, strlen(command)) != 0) {
        close(fd);
        return -1;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

/* ---------- Non-blocking one-shot requests ---------- */

enum {
    IPC_ASYNC_CONNECT = 1,
    IPC_ASYNC_WRITE,
    IPC_ASYNC_READ,
};

void ipc_async_init(IpcAsync *req)
{
    memset(req, 0, sizeof(*req));
    req->fd = -1;
}

void ipc_async_close(IpcAsync *req)
{
    if (req->fd >= 0)
        close(req->fd);
    free(req->buf);
    memset(req, 0, sizeof(*req));
    req->fd = -1;
}

static int ipc_async_try_write(IpcAsync *req)
{
    while (req->cmd_off < req->cmd_len) {
        ssize_t n = send(req->fd, req->cmd + req->cmd_off, req->cmd_len - req->cmd_off,
                         MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            return -1;
        }
        if (n == 0)
            return -1;
        req->cmd_off += (size_t)n;
    }
    return 1;
}

bool ipc_async_start(IpcAsync *req, const char *command)
{
    if (req->fd >= 0)
        return false;
    const char *path = getenv("MANGO_INSTANCE_SIGNATURE");
    if (!path || !*path)
        return false;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path))
        return false;
    memcpy(addr.sun_path, path, strlen(path) + 1);

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return false;
    int rc = connect(fd, (struct sockaddr *)&addr, sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return false;
    }

    size_t cmd_len = strlen(command);
    if (cmd_len + 1 >= sizeof(req->cmd)) {
        close(fd);
        return false;
    }
    memcpy(req->cmd, command, cmd_len);
    req->cmd[cmd_len] = '\n';
    req->cmd_len = cmd_len + 1;
    req->cmd_off = 0;
    req->fd = fd;
    req->buf = NULL;
    req->len = 0;
    req->cap = 0;
    req->started_ns = monotonic_ns();
    req->state = IPC_ASYNC_WRITE;

    if (rc == 0) {
        int wr = ipc_async_try_write(req);
        if (wr < 0) {
            ipc_async_close(req);
            return false;
        }
        if (wr > 0)
            req->state = IPC_ASYNC_READ;
    } else {
        req->state = IPC_ASYNC_CONNECT;
    }
    return true;
}

short ipc_async_events(const IpcAsync *req)
{
    if (req->fd < 0)
        return 0;
    return req->state == IPC_ASYNC_READ ? POLLIN : POLLOUT;
}

static bool ipc_async_append(IpcAsync *req, const char *data, size_t len)
{
    size_t need = req->len + len + 1;
    if (need > req->cap) {
        size_t cap = req->cap ? req->cap : 4096;
        while (cap < need)
            cap *= 2;
        char *next = realloc(req->buf, cap);
        if (!next)
            return false;
        req->buf = next;
        req->cap = cap;
    }
    memcpy(req->buf + req->len, data, len);
    req->len += len;
    req->buf[req->len] = '\0';
    return true;
}

/* Returns 1 when a complete line is in req->buf, 0 while pending, -1 on error. */
int ipc_async_step(IpcAsync *req)
{
    if (req->fd < 0)
        return -1;

    if (req->state == IPC_ASYNC_CONNECT) {
        int err = 0;
        socklen_t err_len = sizeof(err);
        if (getsockopt(req->fd, SOL_SOCKET, SO_ERROR, &err, &err_len) < 0)
            return -1;
        if (err != 0)
            return -1;
        req->state = IPC_ASYNC_WRITE;
    }
    if (req->state == IPC_ASYNC_WRITE) {
        int wr = ipc_async_try_write(req);
        if (wr < 0)
            return -1;
        if (wr == 0)
            return 0;
        req->state = IPC_ASYNC_READ;
    }

    for (;;) {
        char chunk[2048];
        ssize_t n = recv(req->fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return 0;
            return -1;
        }
        if (n == 0)
            return -1;
        if (!ipc_async_append(req, chunk, (size_t)n))
            return -1;
        char *nl = memchr(req->buf, '\n', req->len);
        if (nl) {
            *nl = '\0';
            req->len = (size_t)(nl - req->buf);
            return 1;
        }
    }
}
