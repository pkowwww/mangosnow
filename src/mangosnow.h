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
#define MAX_DEBRIS 320
#define MAX_FX 384
#define MAX_GLINTS 24
#define MAX_PUFFS 40
#define MAX_DUST 48
#define MAX_STREAMS 32
#define MAX_SCENE_ITEMS (MAX_FLAKES + MAX_DEBRIS + MAX_FX)
#define MAX_CONFIG_OVERRIDES 64
#define MAX_PILES 64
#define PILE_DAMAGE_MAX 192
#define MAX_SNOWBALLS 24
#define MAX_SNOWBALL_STACK 3
#define BALL_DAMAGE_PAD 1.06f
#define BAR_PILE_KEY (-1)
#define FIXED_DT (1.0 / 120.0)
#define PILE_BIN 4.0f
#define PILE_RENDER_PAD_X 18.0f
#define PILE_RENDER_PAD_TOP 16.0f
#define PILE_RENDER_PAD_BOTTOM 8.0f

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
typedef struct ThreadPool ThreadPool;

typedef enum {
    SNOW_LAYER_BACKGROUND = 0,
    SNOW_LAYER_BOTTOM = 1,
    SNOW_LAYER_TOP = 2,
    SNOW_LAYER_OVERLAY = 3,
} SnowLayer;

typedef enum {
    SNOW_PALETTE_CLASSIC = 0,
    SNOW_PALETTE_WARM,
    SNOW_PALETTE_COLD,
    SNOW_PALETTE_NIGHT,
    SNOW_PALETTE_CUSTOM,
} SnowPalette;

typedef enum {
    SEASON_SNOW = 0,
    SEASON_LEAVES,
    SEASON_PETALS,
} SnowSeason;

/* Per-season motion tuning applied on top of the built-in behaviour. */
typedef struct {
    float fall; /* fall speed multiplier */
    float sway; /* sway amplitude multiplier */
    float spin; /* tumble speed multiplier */
} SeasonTune;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} SnowColor;

typedef struct {
    bool enabled;
    float density;
    float intensity;
    float speed;
    float size;
} SparkleConfig;

typedef struct {
    bool enabled;
    bool wobble;
    float wobble_intensity;
    bool puffs;
    float puff_intensity;
    bool cursor_trail;
    float trail_intensity;
} LifeConfig;

typedef struct {
    bool enabled;
    float irregularity;
    float overhang;
    float crest;
} PileEdgeConfig;

typedef struct {
    bool enabled;
    float intensity;
    float speed;
    float wind_threshold;
    float height;
} DriftConfig;

typedef struct {
    SnowPalette palette;
    SnowColor flake;
    SnowColor flake_accent;
    SnowColor pile_light;
    SnowColor pile_shadow;
    SnowColor highlight;
    SnowColor stream;
    bool user_colors; /* true once the user picks a palette or explicit color */
} ColorConfig;

typedef struct {
    int count;
    float wind;
    float wind_gust;
    int fps;
    float melt;
    SnowLayer layer;
    float rounding;
    int depth_layers;
    bool snowmen;
    SnowSeason season;
    SeasonTune season_tune;
    ColorConfig colors;
    SparkleConfig sparkles;
    LifeConfig life;
    PileEdgeConfig pile_edges;
    DriftConfig drifts;
} Config;

typedef struct {
    bool valid;
    bool bottom;
    int height;
    int width;
    int margin_top;
    int margin_bottom;
    int margin_left;
    int margin_right;
} BarConfig;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} BarInfo;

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
    bool maximized;
    bool overlay;
    bool focused;
    uint64_t z_stamp;
} ClientInfo;

#define MAX_INPUT_DEVICES 32
#define MAX_INPUT_SEEN 128
#define INPUT_KEY_WORDS 12
#define INPUT_EVENT_DRAG_PRESS 1
#define INPUT_EVENT_DRAG_RELEASE 2
#define INPUT_EVENT_POINTER_PRESS 4
#define INPUT_EVENT_POINTER_RELEASE 8

typedef struct {
    int fd;
    char path[64];
    uint64_t keys[INPUT_KEY_WORDS];
} InputDevice;

typedef struct {
    char path[64];
    uint64_t dev;
    uint64_t ino;
    uint64_t rdev;
    uint64_t ctime;
} InputSeen;

typedef struct {
    bool mouse_down;
    bool started;
    bool gave_up;
    bool release_pending;
    int client_id;
    float press_x;
    float press_y;
    int grab_x;
    int grab_y;
    int card_x;
    int card_y;
    int card_w;
    int card_h;
    int old_x;
    int old_y;
    int old_w;
    int old_h;
    uint64_t press_ns;
    uint64_t release_ns;
    uint64_t release_deadline_ns;
    ClientInfo press_clients[MAX_CLIENTS];
    int press_client_count;
} DragState;

typedef struct {
    int fd;
    int state;
    char cmd[64];
    size_t cmd_len;
    size_t cmd_off;
    char *buf;
    size_t len;
    size_t cap;
    uint64_t started_ns;
} IpcAsync;

typedef struct {
    int x0;
    int y0;
    int x1;
    int y1;
} Rect;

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
    SHAPE_LEAF,
    SHAPE_PETAL,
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
    float area;
    float land_offset;
    float land_age;
    float spin_rate;
    float spin_phase;
    int pile_key;
    SpriteShape shape;
    uint8_t layer;
    uint8_t color;
    bool landed;
    bool debris;
} Flake;

typedef enum {
    FX_NONE = 0,
    FX_SPARKLE,
    FX_PUFF,
    FX_DUST,
    FX_STREAM,
} FxKind;

typedef struct {
    FxKind kind;
    bool active;
    float x;
    float y;
    float prev_x;
    float prev_y;
    float vx;
    float vy;
    float radius;
    float radius0;
    float length;
    float alpha;
    float age;
    float life;
    float phase;
    float drag;
    float gravity;
    float grow;
    int pile_key;
    uint8_t tint;
} FxParticle;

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
    bool dormant; /* client hidden on another tag/fullscreen: keep snow frozen */
    float reveal;
    float shed;
} Pile;

typedef struct {
    bool active;
    int support;
    float x;
    float y;
    float prev_x;
    float prev_y;
    float r;
    float prev_r;
    float vx;
    float vy;
    bool airborne;
    uint64_t formed_order;
    int dmg_x0;
    int dmg_y0;
    int dmg_x1;
    int dmg_y1;
    bool dmg_valid;
} Snowball;

typedef struct {
    int width;
    int height;
    int count;
    int depth_layers;
    SnowSeason season;
    SeasonTune season_tune;
    Flake *flakes;
    Flake debris[MAX_DEBRIS];
    int debris_count;
    Pile piles[MAX_PILES];
    int pile_count;
    float pile_accum;
    Rect pile_damage[PILE_DAMAGE_MAX];
    int pile_damage_count;
    bool pile_damage_overflow;
    Snowball balls[MAX_SNOWBALLS];
    int ball_count;
    bool balls_started;
    uint64_t snowman_seq;
    int held_ball;
    float held_grab_dx;
    float held_grab_dy;
    bool pointer_down;
    bool pointer_meta;
    bool pointer_suppressed;
    bool cursor_valid;
    float cursor_x;
    float cursor_y;
    float cursor_prev_x;
    float cursor_prev_y;
    bool cursor_moved;
    float cursor_vx;
    float cursor_vy;
    float cursor_radius;
    FxParticle fx[MAX_FX];
    int fx_count;
    float sparkle_accum;
    float trail_accum;
    float drift_accum;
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
    bool has_bar;
    bool was_active;
    uint64_t next_frame_ns;
    uint64_t refresh_ns;
    double pace_acc;
    uint64_t last_sim_ns;
    double accum;
    double sim_time;

    SnowScene snow;

    Rect *cur_boxes;
    Rect *last_boxes;
    Rect *damage_rects;
    int damage_capacity;
    const Sprite **cur_sprites;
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
    int32_t refresh_mhz;
    bool has_name;
    bool done;
} WlOutputGlobal;

/* Watches the config file so it can be reloaded live (inotify). */
typedef struct {
    int fd;             /* inotify fd, -1 when watching is unavailable */
    int file_wd;        /* watch on the config file, -1 when unwatched */
    int dir_wd;         /* watch on the parent directory, -1 when unwatched */
    char path[1024];
    char name[256];
    long long mtime_ns; /* mtime of the config as last applied */
    long long size;     /* size of the config as last applied */
} ConfigWatch;

struct App {
    Config cfg;
    BarConfig bar_cfg;
    char config_path[1024];
    bool explicit_config;
    const char *config_overrides[MAX_CONFIG_OVERRIDES];
    int config_override_count;
    ConfigWatch cfg_watch;
    bool debug;
    Sprites sprites;
    ThreadPool *pool;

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
    uint64_t motion_until_ns;
    int last_focused_id;
    uint64_t focus_clock;
    IpcAsync clients_req;
    IpcAsync cursor_req;
    bool cursor_valid;
    float cursor_x;
    float cursor_y;
    float cursor_vx;
    float cursor_vy;
    char cursor_monitor[64];
    uint64_t cursor_last_ns;
    uint64_t next_cursor_ns;
    uint64_t next_monitor_ns;

    InputDevice input_devs[MAX_INPUT_DEVICES];
    int input_dev_count;
    InputSeen input_seen[MAX_INPUT_SEEN];
    int input_seen_count;
    uint64_t next_input_scan_ns;
    bool input_left_down;
    bool input_meta_down;
    bool input_scan_warned;
    DragState drag;

    uint64_t started_ns;
    uint64_t frames_committed;
    bool running;
    bool need_reconcile;
    volatile sig_atomic_t stop;
    volatile sig_atomic_t reload;
};

/* config.c */
void config_defaults(Config *cfg);
bool config_load(Config *cfg, const char *path, bool explicit_path);
const char *config_default_path(void);
bool bar_config_load(BarConfig *bar);
bool config_apply_override(Config *cfg, const char *pair);
bool config_apply_override_where(Config *cfg, const char *pair, const char *where);
void config_print(const Config *cfg);
void config_resolve_colors(Config *cfg);
void config_watch_init(ConfigWatch *w, const char *path);
bool config_watch_consume(ConfigWatch *w);
void config_watch_mark_applied(ConfigWatch *w);
void config_watch_stop(ConfigWatch *w);

/* ipc.c */
int ipc_connect(void);
char *ipc_request(const char *command, int timeout_ms);
int ipc_fetch_monitors(MonitorInfo *out, int max_count, int *count);
int ipc_fetch_clients(ClientInfo *out, int max_count, int *count);
int ipc_parse_clients(const char *line, ClientInfo *out, int max_count, int *count);
int ipc_fetch_cursor(float *x, float *y, char *monitor, size_t monitor_cap);
int ipc_parse_cursor(const char *line, float *x, float *y, char *monitor, size_t monitor_cap);
int ipc_fetch_layer_present(const char *monitor, const char *name, bool *present);
int ipc_watch_connect(void);
void ipc_async_init(IpcAsync *req);
void ipc_async_close(IpcAsync *req);
bool ipc_async_start(IpcAsync *req, const char *command);
short ipc_async_events(const IpcAsync *req);
int ipc_async_step(IpcAsync *req);

/* snow.c */
void snow_init(SnowScene *scene, int width, int height, int count, uint64_t seed);
void snow_free(SnowScene *scene);
void snow_resize(SnowScene *scene, int width, int height);
void snow_set_count(SnowScene *scene, int count);
void snow_set_depth_layers(SnowScene *scene, int layers);
void snow_set_season(SnowScene *scene, const Config *cfg);
void snow_step(SnowScene *scene, const Config *cfg, float dt, double time);
void snow_set_clients(SnowScene *scene, const ClientInfo *clients, int count,
                      const char *monitor, int origin_x, int origin_y, int logical_w,
                      int logical_h, float rounding, const BarInfo *bar);
float snow_pile_height_at(const Pile *pile, float x);
bool snow_pile_open_at(const Pile *pile, float x);
void snow_set_cursor(SnowScene *scene, bool valid, float x, float y, float vx, float vy);
void snow_set_pointer(SnowScene *scene, bool down, bool meta);

/* sprites.c */
bool sprites_init(Sprites *sprites);
void sprites_free(Sprites *sprites);
float sprite_shape_extent(SpriteShape shape);
const Sprite *sprites_pick(const Sprites *sprites, SpriteShape shape, float radius, float scale);

/* render.c */
void render_init(void);
void render_set_palette(const Config *cfg);
uint64_t monotonic_ns(void);
bool render_commit(Output *output, uint64_t now_ns);
bool render_commit_transparent(Output *output);
void render_mark_all_dirty(Output *output);
void render_sync_piles(Output *output);

/* input.c */
void input_scan(App *app, uint64_t now);
int input_read_device(App *app, int index);
int input_find_fd(const App *app, int fd);
void input_close(App *app);

/* wayland.c */
int wayland_init(App *app);
int wayland_reconcile_outputs(App *app);
void wayland_run(App *app);
void wayland_shutdown(App *app);
void refresh_snow_clients(App *app);

/* main.c */
void app_reload_config(App *app);

#endif
