#ifndef WAYLAND_INTERNAL_H
#define WAYLAND_INTERNAL_H

#include "mangosnow.h"

#include <wayland-client.h>

#define IPC_CLIENTS_TIMEOUT_NS 400000000ULL
#define IPC_CURSOR_TIMEOUT_NS 200000000ULL
#define POLL_FAST_NS 33000000ULL
#define POLL_IDLE_NS 200000000ULL

extern const struct wl_registry_listener registry_listener;

void copy_string(char *dst, size_t cap, const char *src);

void destroy_buffers(Output *o);
int create_shm_buffer(App *app, Buffer *b, int width, int height);
int create_dmabuf_buffer(App *app, Buffer *b, int width, int height);

void destroy_output(App *app, Output *o);
bool output_prepare_buffers(Output *o);
Output *find_output_by_name(App *app, const char *name);

void update_fullscreen(App *app);
const ClientInfo *find_client_by_id(const App *app, int id);
bool output_bar_info(const App *app, const Output *o, BarInfo *bar);
void apply_clients(App *app, const ClientInfo *clients, int count);
void watch_disconnect(App *app, uint64_t retry_delay_ns);
void watch_connect(App *app);
void watch_read(App *app);
void clients_req_fail(App *app, uint64_t now);
void poll_clients(App *app, uint64_t now);
void clients_req_step(App *app, short revents, uint64_t now);

void drag_on_clients(App *app, uint64_t now);
void drag_input_press(App *app, uint64_t now);
void drag_input_release(App *app, uint64_t now);
void pointer_input_press(App *app, uint64_t now);
void cursor_req_fail(App *app, uint64_t now);
void poll_cursor(App *app, uint64_t now);
void cursor_req_step(App *app, short revents, uint64_t now);

bool any_output_active(const App *app);
bool output_is_active(const Output *o);
void output_tick(App *app, Output *o, uint64_t now);
int compute_timeout_ms(App *app, uint64_t now);
void check_ipc_timeouts(App *app, uint64_t now);

#endif /* WAYLAND_INTERNAL_H */
