#ifndef MANGOSNOW_H
#define MANGOSNOW_H

#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MAX_OUTPUTS 16
#define MAX_FLAKES 5000
#define MAX_CLIENTS 256
#define BUFFERS_PER_OUTPUT 2
#define MAX_DEBRIS 192
#define MAX_PILES 64
#define PILE_DAMAGE_MAX 64
#define DAMAGE_COLS 5
#define DAMAGE_ROWS 4
#define DAMAGE_CELLS (DAMAGE_COLS * DAMAGE_ROWS)
#define FIXED_DT (1.0 / 120.0)

struct wl_display;
struct wl_registry;
struct wl_compositor;
struct wl_shm;
struct wl_surface;
struct wl_output;
struct wl_buffer;
struct wl_callback;
struct wl_region;
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;
struct wp_viewporter;
struct wp_viewport;
struct zwp_linux_dmabuf_v1;
struct gbm_device;
struct gbm_bo;

typedef struct App App;
typedef struct Output Output;

typedef enum {
    SNOW_LAYER_BACKGROUND = 0,
    SNOW_LAYER_BOTTOM = 1,
    SNOW_LAYER_TOP = 2,
    SNOW_LAYER_OVERLAY = 3,
} SnowLayer;

typedef struct {
    int count;
    float wind;
    int fps;
    float melt;
    SnowLayer layer;
    float rounding;
} Config;

typedef struct {
    char name[64];
    int x;
    int y;
    int width;
    int height;
    double scale;
    bool active;
} MonitorInfo;

typedef struct {
    int id;
    char monitor[64];
    int x;
    int y;
    int width;
    int height;
    bool visible;
    bool minimized;
    bool fullscreen;
    bool floating;
} ClientInfo;

typedef struct {
    int x0;
    int y0;
    int x1;
    int y1;
} Rect;

typedef struct {
    Rect rect;
    Rect cell;
    bool valid;
    bool active;
} DamageCell;

typedef struct {
    struct wl_buffer *wl;
    struct gbm_bo *bo;
    void *map_data;
    uint8_t *dmabuf;
    int dmabuf_stride;
    uint32_t *pixels;
    size_t size;
    int width;
    int height;
    int stride;
    bool busy;
    bool full_dirty;
    Rect *boxes;
    Rect pile_rects[PILE_DAMAGE_MAX];
    int pile_rect_count;
} Buffer;

typedef enum {
    SHAPE_DOT = 0,
    SHAPE_SOFT,
    SHAPE_BOKEH,
    SHAPE_CRYSTAL0,
    SHAPE_CRYSTAL1,
    SHAPE_CRYSTAL2,
    SHAPE_COUNT,
} SpriteShape;

typedef struct {
    int size;
    uint8_t *alpha;
} Sprite;

typedef struct {
    int level_count;
    int sizes[32];
    Sprite sheets[SHAPE_COUNT][32];
} Sprites;

typedef struct {
    float x;
    float y;
    float prev_x;
    float prev_y;
    float vx;
    float vy;
    float radius;
    float alpha;
    float fall;
    float depth;
    float sway;
    float sway_rate;
    float phase;
    float drag_x;
    float drag_y;
    float life;
    float land_offset;
    float land_age;
    int pile_key;
    SpriteShape shape;
    uint8_t layer;
    bool landed;
    bool debris;
} Flake;

typedef struct {
    int key;
    float x;
    float y;
    float width;
    float max_height;
    int count;
    float *bins;
    uint8_t *open;
    float *shown_bins;
    float shown_reveal;
    bool present;
    float reveal;
    float shed;
} Pile;

typedef struct {
    int width;
    int height;
    int count;
    Flake *flakes;
    Flake debris[MAX_DEBRIS];
    int debris_count;
    Pile piles[MAX_PILES];
    int pile_count;
    float pile_accum;
    Rect pile_damage[PILE_DAMAGE_MAX];
    int pile_damage_count;
    bool pile_damage_overflow;
    bool cursor_valid;
    float cursor_x;
    float cursor_y;
    float cursor_vx;
    float cursor_vy;
    float cursor_radius;
    uint64_t rng;
} SnowScene;

struct Output {
    App *app;
    char name[64];

    uint32_t wl_global_name;
    struct wl_output *wl_output;
    bool wl_output_removed;

    int logical_x;
    int logical_y;
    int logical_w;
    int logical_h;
    double scale;

    bool configured;
    bool close_requested;

    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wp_fractional_scale_v1 *fractional;
    struct wp_viewport *viewport;

    Buffer buffers[BUFFERS_PER_OUTPUT];
    int buffer_count;
    int buf_w;
    int buf_h;
    float px_scale_x;
    float px_scale_y;
    bool need_realloc;

    struct wl_callback *frame_cb;
    bool frame_ready;

    bool fullscreen;
    bool was_active;
    uint64_t next_frame_ns;
    uint64_t last_sim_ns;
    double accum;
    double sim_time;

    SnowScene snow;

    Rect *cur_boxes;
    const Sprite **cur_sprites;

    DamageCell cells[DAMAGE_CELLS];
    bool cells_init;
    float render_alpha;
};

typedef struct {
    App *app;
    uint32_t global_name;
    uint32_t version;
    bool used;
    bool removed;
    struct wl_output *obj;
    char name[64];
    bool has_name;
    bool done;
} WlOutputGlobal;

struct App {
    Config cfg;
    bool debug;
    Sprites sprites;

    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wp_fractional_scale_manager_v1 *fs_mgr;
    struct wp_viewporter *viewporter;
    struct zwp_linux_dmabuf_v1 *dmabuf;
    struct gbm_device *gbm;
    int gbm_fd;

    WlOutputGlobal wl_outputs[32];
    int wl_output_count;

    Output *outputs[MAX_OUTPUTS];
    int output_count;

    ClientInfo clients[MAX_CLIENTS];
    int client_count;
    bool have_clients;
    int watch_fd;
    char *watch_buf;
    size_t watch_len;
    size_t watch_cap;
    uint64_t next_watch_retry_ns;
    uint64_t next_poll_ns;
    uint64_t last_clients_ns;
    bool cursor_valid;
    float cursor_x;
    float cursor_y;
    float cursor_vx;
    float cursor_vy;
    char cursor_monitor[64];
    uint64_t cursor_last_ns;
    uint64_t next_cursor_ns;
    uint64_t next_monitor_ns;

    uint64_t started_ns;
    uint64_t frames_committed;
    bool running;
    bool need_reconcile;
    volatile sig_atomic_t stop;
};

/* config.c */
void config_defaults(Config *cfg);
bool config_load(Config *cfg, const char *path, bool explicit_path);
const char *config_default_path(void);

/* ipc.c */
int ipc_connect(void);
char *ipc_request(const char *command, int timeout_ms);
int ipc_fetch_monitors(MonitorInfo *out, int max_count, int *count);
int ipc_fetch_clients(ClientInfo *out, int max_count, int *count);
int ipc_parse_clients(const char *line, ClientInfo *out, int max_count, int *count);
int ipc_fetch_cursor(float *x, float *y, char *monitor, size_t monitor_cap);
int ipc_watch_connect(void);

/* snow.c */
void snow_init(SnowScene *scene, int width, int height, int count, uint64_t seed);
void snow_free(SnowScene *scene);
void snow_resize(SnowScene *scene, int width, int height);
void snow_step(SnowScene *scene, const Config *cfg, float dt, double time);
void snow_set_clients(SnowScene *scene, const ClientInfo *clients, int count,
                      const char *monitor, int origin_x, int origin_y, int logical_w,
                      int logical_h, float rounding);
float snow_pile_height_at(const Pile *pile, float x);
bool snow_pile_open_at(const Pile *pile, float x);
void snow_set_cursor(SnowScene *scene, bool valid, float x, float y, float vx, float vy);

/* sprites.c */
bool sprites_init(Sprites *sprites);
void sprites_free(Sprites *sprites);
float sprite_shape_extent(SpriteShape shape);
const Sprite *sprites_pick(const Sprites *sprites, SpriteShape shape, float radius, float scale);

/* render.c */
void render_init(void);
uint64_t monotonic_ns(void);
bool render_commit(Output *output, uint64_t now_ns);
bool render_commit_transparent(Output *output);
void render_mark_all_dirty(Output *output);
void render_sync_piles(Output *output);

/* wayland.c */
int wayland_init(App *app);
int wayland_reconcile_outputs(App *app);
void wayland_run(App *app);
void wayland_shutdown(App *app);

#endif
