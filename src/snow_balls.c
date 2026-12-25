#include "snow_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Snowballs and snowmen ---------- */

static int ball_root_index(const SnowScene *scene, int index)
{
    int cur = index;
    for (int n = 0; n < MAX_SNOWBALLS; n++) {
        const Snowball *b = &scene->balls[cur];
        int sup = b->support;
        if (sup < 0 || sup >= MAX_SNOWBALLS || !scene->balls[sup].active)
            return cur;
        cur = sup;
    }
    return cur;
}

static int ball_depth(const SnowScene *scene, int index)
{
    int depth = 0;
    int cur = index;
    while (depth < MAX_SNOWBALLS) {
        int sup = scene->balls[cur].support;
        if (sup < 0 || sup >= MAX_SNOWBALLS || !scene->balls[sup].active)
            break;
        depth++;
        cur = sup;
    }
    return depth;
}

static int ball_stack_top(const SnowScene *scene, int root)
{
    int cur = root;
    for (int n = 0; n < MAX_SNOWBALL_STACK + 1; n++) {
        int child = -1;
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            const Snowball *b = &scene->balls[i];
            if (b->active && b->support == cur) {
                child = i;
                break;
            }
        }
        if (child < 0)
            break;
        cur = child;
    }
    return cur;
}

static int ball_stack_size(const SnowScene *scene, int root)
{
    int top = ball_stack_top(scene, root);
    int size = ball_depth(scene, top) + 1;
    if (size > MAX_SNOWBALL_STACK)
        size = MAX_SNOWBALL_STACK;
    return size;
}

float ball_ground_surface(SnowScene *scene, float x)
{
    const Pile *ground = find_pile(scene, 0);
    if (!ground || !ground->present || ground->count <= 0)
        return (float)scene->height;
    float h = snow_pile_height_at(ground, x);
    if (h < 0.0f)
        h = 0.0f;
    return ground->y - h;
}

static void ball_damage_rect(float x, float y, float r, Rect *out)
{
    float pad = r * BALL_DAMAGE_PAD + 2.0f;
    out->x0 = (int)floorf(x - pad);
    out->y0 = (int)floorf(y - pad);
    out->x1 = (int)ceilf(x + pad);
    out->y1 = (int)ceilf(y + pad);
}

static void ball_rect_union(const Rect *a, const Rect *b, Rect *out)
{
    out->x0 = a->x0 < b->x0 ? a->x0 : b->x0;
    out->y0 = a->y0 < b->y0 ? a->y0 : b->y0;
    out->x1 = a->x1 > b->x1 ? a->x1 : b->x1;
    out->y1 = a->y1 > b->y1 ? a->y1 : b->y1;
}

static void ball_add_damage(SnowScene *scene, Snowball *b)
{
    Rect cur;
    Rect dmg;
    ball_damage_rect(b->x, b->y, b->r, &cur);
    dmg = cur;
    if (b->dmg_valid) {
        Rect old = { b->dmg_x0, b->dmg_y0, b->dmg_x1, b->dmg_y1 };
        ball_rect_union(&old, &cur, &dmg);
    }
    snow_add_damage(scene, (float)dmg.x0, (float)dmg.y0, (float)dmg.x1, (float)dmg.y1);
    b->dmg_x0 = cur.x0;
    b->dmg_y0 = cur.y0;
    b->dmg_x1 = cur.x1;
    b->dmg_y1 = cur.y1;
    b->dmg_valid = true;
}

static void ball_add_motion_damage(SnowScene *scene, Snowball *b)
{
    /* Subpixel motion can alter anti-aliased edge pixels even when the
     * integer damage bounds stay the same, so always report moved balls. */
    ball_add_damage(scene, b);
}

static int ball_free_slot(const SnowScene *scene)
{
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        if (!scene->balls[i].active)
            return i;
    }
    return -1;
}

static int ball_spawn(SnowScene *scene, float x)
{
    int slot = ball_free_slot(scene);
    if (slot < 0)
        return -1;
    Snowball *b = &scene->balls[slot];
    memset(b, 0, sizeof(*b));
    b->active = true;
    b->support = -1;
    b->r = rng_range(&scene->rng, BALL_R_START_MIN, BALL_R_START_MAX);
    if (x < b->r + 2.0f)
        x = b->r + 2.0f;
    float max_x = (float)scene->width - b->r - 2.0f;
    if (max_x < b->r)
        max_x = b->r;
    if (x > max_x)
        x = max_x;
    b->x = x;
    b->prev_x = x;
    b->y = ball_ground_surface(scene, x) - b->r;
    b->prev_y = b->y;
    b->prev_r = b->r;
    scene->ball_count++;
    ball_add_damage(scene, b);
    return slot;
}

static void snowballs_start(SnowScene *scene)
{
    scene->balls_started = true;
    static const float fractions[4] = { 0.12f, 0.28f, 0.72f, 0.88f };
    for (int i = 0; i < 4; i++) {
        float x = (float)scene->width * fractions[i] +
                  rng_range(&scene->rng, -18.0f, 18.0f);
        (void)ball_spawn(scene, x);
    }
}

static void ball_spawn_puff(SnowScene *scene, float x, float y)
{
    for (int i = 0; i < 6; i++) {
        float angle = rng_range(&scene->rng, 0.0f, TAU);
        float speed = rng_range(&scene->rng, 25.0f, 70.0f);
        spawn_clump(scene, x + cosf(angle) * 4.0f, y + sinf(angle) * 4.0f,
                    cosf(angle) * speed, sinf(angle) * speed - 20.0f);
    }
}

static void ball_collect_snow(SnowScene *scene, Snowball *ball, float dt)
{
    Pile *ground = find_pile(scene, 0);
    if (!ground || !ground->present)
        return;
    int bin = pile_bin_at(ground, ball->x);
    if (bin < 0 || !ground->open[bin])
        return;
    float speed = fabsf(ball->vx);
    if (speed <= 5.0f)
        return;
    float k = speed * dt / PILE_BIN;
    if (k > 1.0f)
        k = 1.0f;
    float taken = ground->bins[bin] * k;
    if (taken <= 0.0f)
        return;
    ground->bins[bin] -= taken;
    if (ball->r < BALL_R_MAX) {
        float r2 = ball->r * ball->r +
                   taken * PILE_BIN * BALL_GROWTH_FACTOR / 3.14159265f;
        float nr = sqrtf(r2);
        if (nr > BALL_R_MAX)
            nr = BALL_R_MAX;
        ball->r = nr;
    }
}

static float ball_stack_mass(const SnowScene *scene, int index)
{
    int root = ball_root_index(scene, index);
    float mass = 0.0f;
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        const Snowball *b = &scene->balls[i];
        if (b->active && ball_root_index(scene, i) == root)
            mass += b->r * b->r;
    }
    return mass > 1.0f ? mass : 1.0f;
}

static bool ball_stack_can_mount(const SnowScene *scene, int mover_idx, int target_idx)
{
    if (mover_idx < 0 || mover_idx >= MAX_SNOWBALLS || target_idx < 0 ||
        target_idx >= MAX_SNOWBALLS)
        return false;
    const Snowball *mover = &scene->balls[mover_idx];
    if (!mover->active || mover->support >= 0 || mover_idx == target_idx)
        return false;
    int target_root = ball_root_index(scene, target_idx);
    if (target_root == mover_idx || !scene->balls[target_root].active)
        return false;
    int target_stack = ball_stack_size(scene, target_root);
    int mover_stack = ball_stack_size(scene, mover_idx);
    if (mover_stack < 1 || target_stack < 1 ||
        mover_stack + target_stack > MAX_SNOWBALL_STACK)
        return false;
    int top_idx = ball_stack_top(scene, target_root);
    const Snowball *top = &scene->balls[top_idx];
    if (mover->r > top->r * 1.05f + 0.4f || mover->r < top->r * 0.35f)
        return false;
    int cur = mover_idx;
    for (int n = 0; n < MAX_SNOWBALL_STACK; n++) {
        int child = -1;
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            const Snowball *b = &scene->balls[i];
            if (b->active && b->support == cur) {
                child = i;
                break;
            }
        }
        if (child < 0)
            break;
        if (scene->balls[child].r > scene->balls[cur].r * 1.05f + 0.4f ||
            scene->balls[child].r < scene->balls[cur].r * 0.25f)
            return false;
        cur = child;
    }
    return true;
}

static bool ball_try_mount(SnowScene *scene, int mover_idx, int target_idx)
{
    if (!ball_stack_can_mount(scene, mover_idx, target_idx))
        return false;
    Snowball *mover = &scene->balls[mover_idx];
    int target_root = ball_root_index(scene, target_idx);
    int target_stack = ball_stack_size(scene, target_root);
    int mover_stack = ball_stack_size(scene, mover_idx);
    int top_idx = ball_stack_top(scene, target_root);
    const Snowball *top = &scene->balls[top_idx];

    ball_add_damage(scene, mover);
    mover->support = top_idx;
    mover->vx = 0.0f;
    mover->vy = 0.0f;
    mover->airborne = false;
    mover->x = top->x;
    mover->y = top->y - top->r - mover->r;
    mover->prev_x = mover->x;
    mover->prev_y = mover->y;
    ball_spawn_puff(scene, mover->x, mover->y + mover->r * 0.5f);
    if (target_stack + mover_stack >= MAX_SNOWBALL_STACK) {
        scene->snowman_seq++;
        for (int k = 0; k < MAX_SNOWBALLS; k++) {
            if (!scene->balls[k].active)
                continue;
            if (ball_root_index(scene, k) == target_root)
                scene->balls[k].formed_order = scene->snowman_seq;
        }
    }
    /* Stacking changes the face/body drawing of the whole snowman. */
    for (int k = 0; k < MAX_SNOWBALLS; k++) {
        Snowball *b = &scene->balls[k];
        if (b->active && ball_root_index(scene, k) == target_root)
            ball_add_damage(scene, b);
    }
    return true;
}

static bool ball_try_grab(SnowScene *scene)
{
    if (!scene->cursor_valid)
        return false;
    float best = 1.0e9f;
    int pick = -1;
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        const Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        float hit_r = b->r + BALL_GRAB_MARGIN;
        float dx = scene->cursor_x - b->x;
        float dy = scene->cursor_y - b->y;
        float d2 = dx * dx + dy * dy;
        if (d2 > hit_r * hit_r)
            continue;
        float score = d2 / (hit_r * hit_r);
        if (pick < 0 || score < best) {
            pick = i;
            best = score;
        }
    }
    if (pick < 0)
        return false;

    Snowball *b = &scene->balls[pick];
    if (b->support >= 0)
        b->support = -1;
    b->vx = 0.0f;
    b->vy = 0.0f;
    b->airborne = false;
    scene->held_ball = pick;
    scene->held_grab_dx = scene->cursor_x - b->x;
    scene->held_grab_dy = scene->cursor_y - b->y;
    ball_spawn_puff(scene, b->x, b->y + b->r * 0.5f);
    return true;
}

static void ball_drop_held(SnowScene *scene, float cvx, float cvy)
{
    int held = scene->held_ball;
    if (held >= 0 && held < MAX_SNOWBALLS) {
        Snowball *b = &scene->balls[held];
        if (b->active && b->support < 0) {
            float vx = clamp_f(cvx * 0.72f, -BALL_MAX_SPEED, BALL_MAX_SPEED);
            float vy = clamp_f(cvy * 0.72f, -BALL_MAX_SPEED, BALL_MAX_SPEED);
            if (ball_stack_size(scene, held) > 1) {
                vx *= 0.7f;
                vy *= 0.7f;
            }
            b->vx = vx;
            b->vy = vy;
            float ground_y = ball_ground_surface(scene, b->x) - b->r;
            if (b->y < ground_y - 0.75f || vy < -40.0f) {
                b->airborne = true;
            } else {
                b->y = ground_y;
                b->airborne = false;
                b->vy = 0.0f;
            }
            ball_spawn_puff(scene, b->x, b->y + b->r * 0.5f);
        }
    }
    scene->held_ball = -1;
}

void snow_set_pointer(SnowScene *scene, bool down, bool meta)
{
    if (!down)
        scene->pointer_suppressed = false;
    else if (meta)
        scene->pointer_suppressed = true;
    bool want = down && !meta && !scene->pointer_suppressed;
    scene->pointer_meta = meta;
    if (want && !scene->pointer_down) {
        scene->pointer_down = true;
        if (scene->cursor_valid)
            (void)ball_try_grab(scene);
        return;
    }
    if (!want && scene->pointer_down) {
        scene->pointer_down = false;
        ball_drop_held(scene, scene->cursor_vx, scene->cursor_vy);
        return;
    }
    scene->pointer_down = want;
}

static bool ball_step_airborne(SnowScene *scene, int index, float dt)
{
    Snowball *b = &scene->balls[index];
    b->vy += BALL_GRAVITY * dt;
    if (b->vy > BALL_MAX_FALL)
        b->vy = BALL_MAX_FALL;
    b->vx *= expf(-dt / 3.0f);
    float nx = b->x + b->vx * dt;
    float left = b->r;
    float right = (float)scene->width - b->r;
    if (right < left)
        right = left;
    if (nx < left) {
        nx = left;
        if (b->vx < 0.0f)
            b->vx = -b->vx * 0.35f;
    } else if (nx > right) {
        nx = right;
        if (b->vx > 0.0f)
            b->vx = -b->vx * 0.35f;
    }
    b->x = nx;
    b->y += b->vy * dt;
    if (b->y < b->r) {
        b->y = b->r;
        if (b->vy < 0.0f)
            b->vy = 0.0f;
    }

    if (b->vy > -120.0f) {
        int mover_stack = ball_stack_size(scene, index);
        for (int k = 0; k < MAX_SNOWBALLS; k++) {
            const Snowball *t = &scene->balls[k];
            if (k == index || !t->active || t->support >= 0 || t->airborne ||
                k == scene->held_ball)
                continue;
            int target_stack = ball_stack_size(scene, k);
            if (target_stack + mover_stack > MAX_SNOWBALL_STACK)
                continue;
            int top_idx = ball_stack_top(scene, k);
            const Snowball *top = &scene->balls[top_idx];
            float dx = b->x - top->x;
            float touch = b->r + top->r;
            float top_edge = top->y - top->r;
            float bottom = b->y + b->r;
            if (fabsf(dx) > touch * 0.8f || b->y >= top->y ||
                bottom < top_edge - 2.0f)
                continue;
            if (ball_try_mount(scene, index, k))
                return true;
            if (bottom > top_edge && b->vy > 0.0f) {
                b->y = top_edge - b->r;
                b->vy = -b->vy * 0.22f;
                b->vx += (dx >= 0.0f ? 1.0f : -1.0f) * 45.0f;
            }
        }
    }

    float ground_y = ball_ground_surface(scene, b->x) - b->r;
    if (b->y >= ground_y) {
        b->y = ground_y;
        if (b->vy > 160.0f)
            ball_spawn_puff(scene, b->x, ground_y + b->r * 0.4f);
        b->vy = 0.0f;
        b->airborne = false;
        if (fabsf(b->vx) < 0.8f)
            b->vx = 0.0f;
    }
    return false;
}

static void balls_collide(SnowScene *scene)
{
    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *a = &scene->balls[i];
        if (!a->active || a->support >= 0 || i == scene->held_ball || a->airborne)
            continue;
        for (int j = i + 1; j < MAX_SNOWBALLS; j++) {
            Snowball *b = &scene->balls[j];
            if (!b->active || b->support >= 0 || j == scene->held_ball || b->airborne)
                continue;
            float touch = a->r + b->r;
            float dist = fabsf(a->x - b->x);
            if (dist >= touch)
                continue;
            bool a_moving = fabsf(a->vx) > BALL_COLLIDE_SPEED;
            bool b_moving = fabsf(b->vx) > BALL_COLLIDE_SPEED;
            if (a_moving != b_moving) {
                int mover_idx = a_moving ? i : j;
                int target_idx = a_moving ? j : i;
                Snowball *mover = &scene->balls[mover_idx];
                Snowball *target = &scene->balls[target_idx];
                bool toward = (mover->x < target->x && mover->vx > 0.0f) ||
                              (mover->x > target->x && mover->vx < 0.0f);
                if (toward && ball_stack_can_mount(scene, mover_idx, target_idx)) {
                    if (ball_try_mount(scene, mover_idx, target_idx)) {
                        if (mover_idx == i)
                            break;
                        continue;
                    }
                }
            }
            /* A ball in the air passes over others and lets ball_step_airborne
             * decide whether it lands on top or keeps falling. */
            if (a->airborne || b->airborne)
                continue;

            float ma = ball_stack_mass(scene, i);
            float mb = ball_stack_mass(scene, j);
            float total = ma + mb;
            float va = a->vx;
            float vb = b->vx;
            const float rest = 0.28f;
            float va2 = ((ma - rest * mb) * va + (1.0f + rest) * mb * vb) / total;
            float vb2 = ((mb - rest * ma) * vb + (1.0f + rest) * ma * va) / total;
            a->vx = fabsf(va2) < 0.8f ? 0.0f : va2;
            b->vx = fabsf(vb2) < 0.8f ? 0.0f : vb2;

            float overlap = touch - dist;
            bool a_left = a->x <= b->x;
            float shift_a = overlap * (mb / total);
            float shift_b = overlap * (ma / total);
            if (a_left) {
                a->x -= shift_a;
                b->x += shift_b;
            } else {
                a->x += shift_a;
                b->x -= shift_b;
            }
            float max_x = (float)scene->width;
            if (a->x < a->r)
                a->x = a->r;
            if (b->x < b->r)
                b->x = b->r;
            if (a->x > max_x - a->r)
                a->x = max_x - a->r;
            if (b->x > max_x - b->r)
                b->x = max_x - b->r;
        }
    }
}

void snow_step_balls(SnowScene *scene, const Config *cfg, float dt)
{
    if (!cfg->snowmen || scene->width <= 0 || scene->height <= 0)
        return;
    if (!scene->balls_started)
        snowballs_start(scene);

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        b->prev_x = b->x;
        b->prev_y = b->y;
        b->prev_r = b->r;
    }

    if (scene->held_ball >= 0) {
        int held = scene->held_ball;
        Snowball *hb = &scene->balls[held];
        if (!hb->active || !scene->pointer_down || scene->pointer_meta) {
            ball_drop_held(scene, 0.0f, 0.0f);
        } else if (scene->cursor_valid) {
            float nx = scene->cursor_x - scene->held_grab_dx;
            float ny = scene->cursor_y - scene->held_grab_dy;
            float left = hb->r;
            float right = (float)scene->width - hb->r;
            if (right < left)
                right = left;
            if (nx < left)
                nx = left;
            else if (nx > right)
                nx = right;
            float ground_y = ball_ground_surface(scene, nx) - hb->r;
            if (ny > ground_y)
                ny = ground_y;
            if (ny < hb->r)
                ny = hb->r;
            hb->x = nx;
            hb->y = ny;
            hb->vx = 0.0f;
            hb->vy = 0.0f;
            hb->airborne = false;
        } else {
            ball_drop_held(scene, 0.0f, 0.0f);
        }
    }
    scene->cursor_moved = false;

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active || b->support >= 0 || i == scene->held_ball)
            continue;
        if (b->airborne) {
            (void)ball_step_airborne(scene, i, dt);
            if (!b->active || b->support >= 0 || b->airborne)
                continue;
        }
        int stack = ball_stack_size(scene, i);
        float tau = stack > 1 ? BALL_STACK_FRICTION_TAU : BALL_FRICTION_TAU;
        b->vx *= expf(-dt / tau);
        if (fabsf(b->vx) < 0.8f)
            b->vx = 0.0f;
        if (stack == 1)
            ball_collect_snow(scene, b, dt);
        float nx = b->x + b->vx * dt;
        float left = b->r;
        float right = (float)scene->width - b->r;
        if (right < left)
            right = left;
        if (nx < left) {
            nx = left;
            if (b->vx < 0.0f)
                b->vx = -b->vx * 0.35f;
        } else if (nx > right) {
            nx = right;
            if (b->vx > 0.0f)
                b->vx = -b->vx * 0.35f;
        }
        b->x = nx;
        float gy = ball_ground_surface(scene, b->x) - b->r;
        if (gy > b->y + 6.0f) {
            b->airborne = true;
            b->vy = 0.0f;
        } else {
            b->y = gy;
        }
    }

    balls_collide(scene);

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active || b->support >= 0 || i == scene->held_ball || b->airborne)
            continue;
        b->y = ball_ground_surface(scene, b->x) - b->r;
    }

    for (int depth = 1; depth < MAX_SNOWBALL_STACK; depth++) {
        for (int i = 0; i < MAX_SNOWBALLS; i++) {
            Snowball *b = &scene->balls[i];
            if (!b->active || b->support < 0)
                continue;
            if (ball_depth(scene, i) != depth)
                continue;
            int sup = b->support;
            if (sup < 0 || sup >= MAX_SNOWBALLS || !scene->balls[sup].active) {
                b->support = -1;
                b->airborne = true;
                b->vx = 0.0f;
                b->vy = 0.0f;
                continue;
            }
            Snowball *s = &scene->balls[sup];
            b->x = s->x;
            b->y = s->y - s->r - b->r;
        }
    }

    for (int i = 0; i < MAX_SNOWBALLS; i++) {
        Snowball *b = &scene->balls[i];
        if (!b->active)
            continue;
        bool moved = b->x != b->prev_x || b->y != b->prev_y ||
                     b->r != b->prev_r;
        if (moved)
            ball_add_motion_damage(scene, b);
    }
}
