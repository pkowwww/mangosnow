#ifndef SNOW_INTERNAL_H
#define SNOW_INTERNAL_H

#include "mangosnow.h"

#define MARGIN 80.0f
#define TOP_SPAWN 60.0f
#define TAU 6.28318530717958647692f

/* PILE_BIN lives in mangosnow.h so rendering and simulation agree. */
#define PILE_REPOSE 0.7f
#define PILE_GROWTH 0.1f
#define PILE_LEDGE_CHANCE 0.12f
#define PILE_BAR_CHANCE 0.35f
#define PILE_GROUND_CHANCE 0.6f
#define PILE_CLUMP_AREA 16.0f
#define PILE_SETTLE_TIME 1.8f
#define PILE_HEIGHT 12.0f
#define PILE_UPDATE_DT (1.0f / 30.0f)
#define PILE_SEGMENTS_MAX 64

#define BALL_R_START_MIN 9.0f
#define BALL_R_START_MAX 11.0f
#define BALL_R_MAX 26.0f
#define BALL_GROWTH_FACTOR 2.0f
#define BALL_FRICTION_TAU 0.75f
#define BALL_STACK_FRICTION_TAU 0.4f
#define BALL_MAX_SPEED 900.0f
#define BALL_GRAVITY 1450.0f
#define BALL_MAX_FALL 1600.0f
#define BALL_GRAB_MARGIN 8.0f
#define BALL_COLLIDE_SPEED 8.0f

float rng_unit(uint64_t *state);
float rng_range(uint64_t *state, float lo, float hi);
float clamp_f(float v, float lo, float hi);
float noise3(float x, float y, float z);
float snow_wind_at(const Config *cfg, float time);
void cursor_affect(bool has_cursor, float cursor_x, float cursor_y, float cursor_vx,
                   float cursor_vy, float cursor_radius, float dt, float fx, float fy,
                   float *vx, float *vy);
void spawn_flake(Flake *f, SnowScene *scene, bool initial, int forced_layer);
bool spawn_clump_area(SnowScene *scene, float x, float y, float vx, float vy, float area);
void spawn_clump(SnowScene *scene, float x, float y, float vx, float vy);
void release_landed(SnowScene *scene, int key);

Pile *find_pile(SnowScene *scene, int key);
int pile_bin_at(const Pile *pile, float x);
void pile_free(Pile *pile);
void snow_add_damage(SnowScene *scene, float x0, float y0, float x1, float y1);

void pile_deposit(Pile *pile, float x, float area);
bool try_land(SnowScene *scene, const Config *cfg, Flake *flake, float foot_before,
              float foot);
bool debris_try_land(SnowScene *scene, const Config *cfg, Flake *flake, float foot_before,
                     float foot);
void pile_update(SnowScene *scene, Pile *pile, float dt, double time, float growth,
                 float melt_time);

float ball_ground_surface(SnowScene *scene, float x);
void snow_step_balls(SnowScene *scene, const Config *cfg, float dt);

void snow_fx_land_puff(SnowScene *scene, const Config *cfg, float x, float y, float size,
                       bool debris);
void snow_fx_step(SnowScene *scene, const Config *cfg, float dt, double time, float wind);

#endif /* SNOW_INTERNAL_H */
