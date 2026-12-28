#include "snow_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Piles ---------- */

Pile *find_pile(SnowScene *scene, int key)
{
    for (int i = 0; i < scene->pile_count; i++) {
        if (scene->piles[i].key == key)
            return &scene->piles[i];
    }
    return NULL;
}

int pile_bin_at(const Pile *pile, float x)
{
    float pos = (x - pile->x) / PILE_BIN;
    if (pos < 0.0f)
        return -1;
    int i = (int)pos;
    if (i >= pile->count)
        return -1;
    return i;
}

bool snow_pile_open_at(const Pile *pile, float x)
{
    if (!snow_pile_spans_x(pile, x))
        return false;
    int i = pile_bin_at(pile, x);
    return i >= 0 && pile->open[i] != 0;
}

bool snow_pile_spans_x(const Pile *pile, float x)
{
    if (!pile || pile->seg_count <= 0)
        return false;
    int lo = 0;
    int hi = pile->seg_count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        if (x < pile->seg_s[mid])
            hi = mid - 1;
        else if (x >= pile->seg_e[mid])
            lo = mid + 1;
        else
            return true;
    }
    return false;
}

float snow_pile_height_at(const Pile *pile, float x)
{
    if (pile->count <= 0)
        return 0.0f;
    float pos = (x - pile->x) / PILE_BIN - 0.5f;
    float fl = floorf(pos);
    int i = (int)fl;
    float t = pos - fl;
    int last = pile->count - 1;
    bool walled = pile->key == 0;
    float h0;
    float h1;
    if (walled) {
        int a = i < 0 ? 0 : (i > last ? last : i);
        int b = i + 1 < 0 ? 0 : (i + 1 > last ? last : i + 1);
        h0 = pile->bins[a];
        h1 = pile->bins[b];
    } else {
        h0 = (i < 0 || i > last) ? 0.0f : pile->bins[i];
        int j = i + 1;
        h1 = (j < 0 || j > last) ? 0.0f : pile->bins[j];
    }
    return h0 + (h1 - h0) * t;
}

static bool pile_alloc(Pile *pile, int count)
{
    pile->bins = calloc((size_t)count, sizeof(float));
    pile->open = malloc((size_t)count);
    pile->shown_bins = calloc((size_t)count, sizeof(float));
    pile->cut = calloc((size_t)count, 1);
    if (!pile->bins || !pile->open || !pile->shown_bins || !pile->cut) {
        free(pile->bins);
        free(pile->open);
        free(pile->shown_bins);
        free(pile->cut);
        pile->bins = NULL;
        pile->open = NULL;
        pile->shown_bins = NULL;
        pile->cut = NULL;
        return false;
    }
    memset(pile->open, 1, (size_t)count);
    pile->count = count;
    pile->shed = 0.0f;
    pile->reveal = 0.0f;
    pile->shown_reveal = 0.0f;
    return true;
}

void pile_free(Pile *pile)
{
    free(pile->bins);
    free(pile->open);
    free(pile->shown_bins);
    free(pile->cut);
    memset(pile, 0, sizeof(*pile));
}

void snow_add_damage(SnowScene *scene, float x0, float y0, float x1, float y1)
{
    if (x1 <= x0 || y1 <= y0)
        return;
    Rect r;
    r.x0 = (int)floorf(x0) - 1;
    r.y0 = (int)floorf(y0) - 1;
    r.x1 = (int)ceilf(x1) + 1;
    r.y1 = (int)ceilf(y1) + 1;
    for (int i = 0; i < scene->pile_damage_count; i++) {
        Rect *e = &scene->pile_damage[i];
        if (r.x0 <= e->x1 + 2 && e->x0 <= r.x1 + 2 && r.y0 <= e->y1 + 2 &&
            e->y0 <= r.y1 + 2) {
            if (r.x0 < e->x0)
                e->x0 = r.x0;
            if (r.y0 < e->y0)
                e->y0 = r.y0;
            if (r.x1 > e->x1)
                e->x1 = r.x1;
            if (r.y1 > e->y1)
                e->y1 = r.y1;
            return;
        }
    }
    if (scene->pile_damage_count >= PILE_DAMAGE_MAX) {
        scene->pile_damage_overflow = true;
        return;
    }
    scene->pile_damage[scene->pile_damage_count++] = r;
}

static void pile_add_damage(SnowScene *scene, const Pile *pile)
{
    snow_add_damage(scene, pile->x - PILE_RENDER_PAD_X,
                    pile->y - pile->max_height - PILE_RENDER_PAD_TOP,
                    pile->x + pile->width + PILE_RENDER_PAD_X,
                    pile->y + PILE_RENDER_PAD_BOTTOM);
}


static void pile_calc_open(float x, int count, const float *seg_s, const float *seg_e,
                           int seg_count, uint8_t *out)
{
    for (int i = 0; i < count; i++) {
        float center = x + ((float)i + 0.5f) * PILE_BIN;
        bool open = false;
        for (int s = 0; s < seg_count; s++) {
            if (center >= seg_s[s] && center < seg_e[s]) {
                open = true;
                break;
            }
        }
        out[i] = open ? 1u : 0u;
    }
}

static bool pile_raw_open_at(float x, const uint8_t *open, int count, float at)
{
    float pos = (at - x) / PILE_BIN;
    if (pos < 0.0f)
        return false;
    int i = (int)pos;
    return i >= 0 && i < count && open[i] != 0;
}

static void pile_detach_bins(SnowScene *scene, const Pile *pile, const uint8_t *mask)
{
    if (!pile || pile->count <= 0)
        return;
    float total = 0.0f;
    for (int i = 0; i < pile->count; i++) {
        if (mask[i] && pile->bins[i] > 0.001f)
            total += pile->bins[i] * PILE_BIN;
    }
    if (total <= 0.001f)
        return;

    int avail = MAX_DEBRIS - scene->debris_count;
    if (avail <= 0) {
        Pile *ground = find_pile(scene, 0);
        if (ground && ground->present && ground != pile) {
            for (int i = 0; i < pile->count; i++) {
                if (!mask[i] || pile->bins[i] <= 0.001f)
                    continue;
                float x = pile->x + ((float)i + 0.5f) * PILE_BIN;
                if (snow_pile_open_at(ground, x))
                    pile_deposit(ground, x, pile->bins[i] * PILE_BIN);
            }
        }
        return;
    }

    int want = (int)ceilf(total / PILE_CLUMP_AREA);
    if (want < 1)
        want = 1;
    if (want > avail)
        want = avail;
    if (want > 160)
        want = 160;
    float step = total / (float)want;
    int bi = 0;
    float cum = 0.0f;
    for (int k = 0; k < want; k++) {
        float target = ((float)k + 0.5f) * step;
        while (bi < pile->count) {
            if (!mask[bi] || pile->bins[bi] <= 0.001f) {
                bi++;
                continue;
            }
            float area = pile->bins[bi] * PILE_BIN;
            if (cum + area >= target)
                break;
            cum += area;
            bi++;
        }
        if (bi >= pile->count)
            break;
        float area = pile->bins[bi] * PILE_BIN;
        float t = area > 1e-5f ? clamp_f((target - cum) / area, 0.0f, 0.999f) : 0.0f;
        float x = pile->x + ((float)bi + t) * PILE_BIN;
        float h = pile->bins[bi];
        float y = pile->y - rng_range(&scene->rng, 0.4f, h > 0.4f ? h : 0.4f);
        float vx = rng_range(&scene->rng, -18.0f, 18.0f);
        float vy = rng_range(&scene->rng, -25.0f, 0.0f);
        (void)spawn_clump_area(scene, x, y, vx, vy, step);
    }
}

/* A window can disappear while it is hidden on another tag. Its snow should
 * not visibly fall from a non-existent surface, so respawn the flakes that
 * were resting on it from the top instead. */
static void respawn_landed(SnowScene *scene, int key)
{
    for (int i = 0; i < scene->count; i++) {
        Flake *f = &scene->flakes[i];
        if (f->landed && f->pile_key == key) {
            f->landed = false;
            spawn_flake(f, scene, false, f->layer);
        }
    }
}

static void pile_detach_all(SnowScene *scene, Pile *pile)
{
    if (!pile || pile->count <= 0)
        return;
    bool any = false;
    for (int i = 0; i < pile->count; i++) {
        if (pile->bins[i] > 0.001f) {
            any = true;
            break;
        }
    }
    if (!any)
        return;
    uint8_t *mask = calloc((size_t)pile->count, 1);
    if (!mask)
        return;
    for (int i = 0; i < pile->count; i++) {
        if (pile->bins[i] > 0.001f)
            mask[i] = 1;
    }
    pile_detach_bins(scene, pile, mask);
    free(mask);
    memset(pile->bins, 0, (size_t)pile->count * sizeof(float));
    memset(pile->shown_bins, 0, (size_t)pile->count * sizeof(float));
    if (pile->cut)
        memset(pile->cut, 0, (size_t)pile->count);
}

static bool pile_reopen(SnowScene *scene, Pile *pile, const float *seg_s,
                        const float *seg_e, int seg_count)
{
    uint8_t *new_open = malloc((size_t)pile->count);
    if (!new_open)
        return false;
    pile_calc_open(pile->x, pile->count, seg_s, seg_e, seg_count, new_open);
    bool changed = false;
    for (int i = 0; i < pile->count; i++) {
        if (pile->open[i] != new_open[i]) {
            changed = true;
            break;
        }
    }
    if (!changed) {
        free(new_open);
        return false;
    }
    if (pile->key != 0) {
        uint8_t *mask = calloc((size_t)pile->count, 1);
        if (mask) {
            for (int i = 0; i < pile->count; i++) {
                if (!new_open[i] && pile->bins[i] > 0.001f)
                    mask[i] = 1;
            }
            pile_detach_bins(scene, pile, mask);
            free(mask);
        }
        for (int i = 0; i < pile->count; i++) {
            if (!new_open[i])
                pile->bins[i] = 0.0f;
        }
    }
    memcpy(pile->open, new_open, (size_t)pile->count);
    free(new_open);
    return true;
}

static void pile_store_segments(Pile *pile, const float *seg_s, const float *seg_e,
                                int seg_count)
{
    int n = seg_count;
    if (n < 0)
        n = 0;
    if (n > PILE_SEGMENTS_MAX)
        n = PILE_SEGMENTS_MAX;
    pile->seg_count = n;
    for (int i = 0; i < n; i++) {
        pile->seg_s[i] = seg_s[i];
        pile->seg_e[i] = seg_e[i];
    }
}

static bool pile_segments_differ(const Pile *pile, const float *seg_s, const float *seg_e,
                                 int seg_count)
{
    int n = seg_count;
    if (n < 0)
        n = 0;
    if (n > PILE_SEGMENTS_MAX)
        n = PILE_SEGMENTS_MAX;
    if (pile->seg_count != n)
        return true;
    for (int i = 0; i < n; i++) {
        if (fabsf(pile->seg_s[i] - seg_s[i]) > 0.001f ||
            fabsf(pile->seg_e[i] - seg_e[i]) > 0.001f)
            return true;
    }
    return false;
}

static void pile_rebuild(SnowScene *scene, Pile *pile, float nx, float ny, float nwidth,
                         int ncount, float nmax, const float *seg_s, const float *seg_e,
                         int seg_count, bool keep_snow)
{
    int ocount = pile->count;
    float *obins = pile->bins;
    uint8_t *oopen = pile->open;
    float *oshown = pile->shown_bins;
    uint8_t *ocut = pile->cut;

    float *nbins = calloc((size_t)ncount, sizeof(float));
    uint8_t *nopen = malloc((size_t)ncount);
    float *nshown = calloc((size_t)ncount, sizeof(float));
    uint8_t *ncut = calloc((size_t)ncount, 1);
    uint8_t *mask = calloc((size_t)ocount, 1);
    if (!nbins || !nopen || !nshown || !ncut || !mask) {
        free(nbins);
        free(nopen);
        free(nshown);
        free(ncut);
        free(mask);
        return;
    }
    pile_calc_open(nx, ncount, seg_s, seg_e, seg_count, nopen);

    if (keep_snow) {
        int shift = (int)llroundf((nx - pile->x) / PILE_BIN);
        for (int i = 0; i < ocount; i++) {
            float h = obins[i];
            if (h <= 0.001f)
                continue;
            int ni = i - shift;
            bool in_range = ni >= 0 && ni < ncount;
            bool keep;
            if (pile->key == 0)
                keep = in_range;
            else
                keep = in_range && nopen[ni] && oopen[i];
            if (keep)
                nbins[ni] = h;
            else
                mask[i] = 1;
            if (ni >= 0 && ni < ncount && ocut && ocut[i])
                ncut[ni] = 1;
        }
        for (int i = 0; i < scene->count; i++) {
            Flake *f = &scene->flakes[i];
            if (!f->landed || f->pile_key != pile->key)
                continue;
            float ax = pile->x + f->land_offset;
            float offset = ax - nx;
            if (offset < 0.0f || offset >= nwidth ||
                !pile_raw_open_at(nx, nopen, ncount, ax)) {
                f->landed = false;
                f->vx = 0.0f;
                f->vy = 0.0f;
            } else {
                f->land_offset = offset;
            }
        }
    } else {
        for (int i = 0; i < ocount; i++) {
            if (obins[i] > 0.001f)
                mask[i] = 1;
        }
        release_landed(scene, pile->key);
    }

    pile_detach_bins(scene, pile, mask);
    free(mask);
    free(obins);
    free(oopen);
    free(oshown);
    free(ocut);

    pile->x = nx;
    pile->y = ny;
    pile->width = nwidth;
    pile->count = ncount;
    pile->max_height = nmax;
    pile->bins = nbins;
    pile->open = nopen;
    pile->shown_bins = nshown;
    pile->cut = ncut;
    pile->shed = 0.0f;
    for (int i = 0; i < ncount; i++) {
        if (nbins[i] > nmax)
            nbins[i] = nmax;
    }
    memcpy(nshown, nbins, (size_t)ncount * sizeof(float));
    pile_store_segments(pile, seg_s, seg_e, seg_count);
    pile->shown_reveal = pile->reveal;
}

static void place_pile(SnowScene *scene, int key, float x, float y, float width,
                       float max_height, const float *seg_s, const float *seg_e, int seg_count)
{
    if (width <= 0.0f)
        return;
    float nx = floorf(x / PILE_BIN) * PILE_BIN;
    float right = ceilf((x + width) / PILE_BIN) * PILE_BIN;
    if (right <= nx)
        right = nx + PILE_BIN;
    float nwidth = right - nx;
    int ncount = (int)llroundf(nwidth / PILE_BIN);
    if (ncount < 1)
        ncount = 1;

    Pile *pile = find_pile(scene, key);
    if (!pile) {
        if (scene->pile_count >= MAX_PILES)
            return;
        pile = &scene->piles[scene->pile_count];
        memset(pile, 0, sizeof(*pile));
        pile->key = key;
        pile->x = nx;
        pile->y = y;
        pile->width = nwidth;
        pile->max_height = max_height;
        if (!pile_alloc(pile, ncount))
            return;
        pile_calc_open(nx, ncount, seg_s, seg_e, seg_count, pile->open);
        pile_store_segments(pile, seg_s, seg_e, seg_count);
        pile->present = true;
        pile->reveal = 0.0f;
        pile->shown_reveal = 0.0f;
        scene->pile_count++;
        pile_add_damage(scene, pile);
        return;
    }

    bool was_present = pile->present;
    bool was_dormant = pile->dormant;
    float old_y = pile->y;
    bool moved_up = was_present && y < old_y - 0.001f;
    bool small_down = was_present && !moved_up && y - old_y <= 4.0f;
    bool keep_snow = !was_present || moved_up || small_down;
    float ny = small_down ? old_y : y;

    bool moved = fabsf(nx - pile->x) > 0.001f || fabsf(ny - old_y) > 0.001f;
    bool resized = ncount != pile->count || fabsf(pile->width - nwidth) > 0.001f;
    bool height_changed = fabsf(pile->max_height - max_height) > 0.01f;

    if (!moved && !resized && !height_changed && was_present) {
        pile->dormant = false;
        bool segments_changed = pile_segments_differ(pile, seg_s, seg_e, seg_count);
        pile_store_segments(pile, seg_s, seg_e, seg_count);
        if (pile_reopen(scene, pile, seg_s, seg_e, seg_count) || segments_changed)
            pile_add_damage(scene, pile);
        return;
    }

    if (was_present)
        pile_add_damage(scene, pile);

    pile_rebuild(scene, pile, nx, ny, nwidth, ncount, max_height, seg_s, seg_e, seg_count,
                 keep_snow);
    pile->dormant = false;
    if (!pile->present) {
        pile->present = true;
        if (!was_dormant) {
            pile->reveal = 0.0f;
            pile->shown_reveal = 0.0f;
        }
    }
    pile_add_damage(scene, pile);
}

static int cut_segments(float *seg_s, float *seg_e, int count, float cut_s, float cut_e)
{
    float ns[PILE_SEGMENTS_MAX];
    float ne[PILE_SEGMENTS_MAX];
    int out = 0;
    for (int i = 0; i < count; i++) {
        float s = seg_s[i];
        float e = seg_e[i];
        if (e <= cut_s || s >= cut_e) {
            if (out < PILE_SEGMENTS_MAX) {
                ns[out] = s;
                ne[out] = e;
                out++;
            }
            continue;
        }
        if (s < cut_s && out < PILE_SEGMENTS_MAX) {
            ns[out] = s;
            ne[out] = cut_s;
            out++;
        }
        if (e > cut_e && out < PILE_SEGMENTS_MAX) {
            ns[out] = cut_e;
            ne[out] = e;
            out++;
        }
    }
    for (int i = 0; i < out; i++) {
        seg_s[i] = ns[i];
        seg_e[i] = ne[i];
    }
    return out;
}

void snow_set_clients(SnowScene *scene, const ClientInfo *clients, int count,
                      const char *monitor, int origin_x, int origin_y, int logical_w,
                      int logical_h, float rounding, const BarInfo *bar)
{
    if (scene->count <= 0 || logical_w <= 0 || logical_h <= 0)
        return;

    float ground_s[PILE_SEGMENTS_MAX] = {0.0f};
    float ground_e[PILE_SEGMENTS_MAX] = {(float)logical_w};
    int ground_count = 1;
    for (int i = 0; i < count && ground_count > 0; i++) {
        const ClientInfo *c = &clients[i];
        if (!c->visible || c->minimized)
            continue;
        if (strcmp(c->monitor, monitor) != 0)
            continue;
        float top = (float)(c->y - origin_y);
        float bottom = top + (float)c->height;
        if (bottom <= (float)logical_h - PILE_HEIGHT * 1.5f || top >= (float)logical_h)
            continue;
        float cut_s = (float)(c->x - origin_x);
        float cut_e = cut_s + (float)c->width;
        ground_count = cut_segments(ground_s, ground_e, ground_count, cut_s, cut_e);
    }
    place_pile(scene, 0, 0.0f, (float)logical_h, (float)logical_w, PILE_HEIGHT * 1.5f,
               ground_s, ground_e, ground_count);

    int seen[MAX_PILES];
    int seen_count = 0;
    seen[seen_count++] = 0;

    if (bar && bar->width > 0 && bar->height > 0) {
        float bx0 = (float)bar->x;
        float bx1 = (float)(bar->x + bar->width);
        if (bx0 < 0.0f)
            bx0 = 0.0f;
        if (bx1 > (float)logical_w)
            bx1 = (float)logical_w;
        float by = (float)bar->y;
        if (bx1 - bx0 >= PILE_BIN * 3.0f && by >= 1.0f &&
            by <= (float)logical_h - 2.0f) {
            float seg_s[1] = { bx0 };
            float seg_e[1] = { bx1 };
            place_pile(scene, BAR_PILE_KEY, bx0, by, bx1 - bx0, PILE_HEIGHT,
                       seg_s, seg_e, 1);
            if (seen_count < MAX_PILES)
                seen[seen_count++] = BAR_PILE_KEY;
        }
    }

    for (int i = 0; i < count; i++) {
        const ClientInfo *c = &clients[i];
        if (!c->visible || c->minimized || c->fullscreen)
            continue;
        if (strcmp(c->monitor, monitor) != 0)
            continue;
        float local_y = (float)(c->y - origin_y);
        if (local_y < 1.0f || local_y > (float)logical_h - 2.0f)
            continue;
        float inset = rounding * 0.6f;
        float x0 = (float)(c->x - origin_x) + inset;
        float x1 = (float)(c->x + c->width - origin_x) - inset;
        if (x0 < 0.0f)
            x0 = 0.0f;
        if (x1 > (float)logical_w)
            x1 = (float)logical_w;
        if (x1 - x0 < PILE_BIN * 3.0f)
            continue;

        float seg_s[PILE_SEGMENTS_MAX];
        float seg_e[PILE_SEGMENTS_MAX];
        int seg_count = 1;
        seg_s[0] = x0;
        seg_e[0] = x1;

        for (int j = i + 1; j < count && seg_count > 0; j++) {
            const ClientInfo *o = &clients[j];
            if (o->id == c->id || !o->visible || o->minimized)
                continue;
            if (strcmp(o->monitor, monitor) != 0)
                continue;
            float band_top = local_y - PILE_HEIGHT;
            float band_bottom = local_y + 1.0f;
            float o_top = (float)(o->y - origin_y);
            float o_bottom = o_top + (float)o->height;
            if (o_bottom <= band_top || o_top >= band_bottom)
                continue;
            float cut_s = (float)(o->x - origin_x);
            float cut_e = (float)(o->x + o->width - origin_x);
            seg_count = cut_segments(seg_s, seg_e, seg_count, cut_s, cut_e);
        }

        int kept = 0;
        for (int s = 0; s < seg_count; s++) {
            if (seg_e[s] - seg_s[s] >= PILE_BIN * 3.0f) {
                seg_s[kept] = seg_s[s];
                seg_e[kept] = seg_e[s];
                kept++;
            }
        }
        if (kept == 0)
            continue;

        int key = c->id;
        place_pile(scene, key, x0, local_y, x1 - x0, PILE_HEIGHT, seg_s, seg_e, kept);
        if (seen_count < MAX_PILES)
            seen[seen_count++] = key;
    }

    for (int i = scene->pile_count - 1; i >= 0; i--) {
        Pile *pile = &scene->piles[i];
        if (pile->key == 0)
            continue;
        bool is_seen = false;
        for (int s = 0; s < seen_count; s++) {
            if (seen[s] == pile->key) {
                is_seen = true;
                break;
            }
        }
        if (is_seen)
            continue;

        const ClientInfo *owner = NULL;
        for (int j = 0; j < count; j++) {
            if (clients[j].id == pile->key) {
                owner = &clients[j];
                break;
            }
        }
        bool alive_on_monitor = owner && strcmp(owner->monitor, monitor) == 0;
        if (alive_on_monitor) {
            /* Mango keeps reporting clients on inactive tags with
             * is_visible=false. Hide the pile instead of detaching it so the
             * snow is still there when the user switches back. */
            if (pile->present) {
                pile_add_damage(scene, pile);
                pile->present = false;
            }
            pile->dormant = true;
            continue;
        }
        bool was_dormant = pile->dormant;
        if (pile->present) {
            pile_add_damage(scene, pile);
            pile->present = false;
        }
        if (was_dormant) {
            respawn_landed(scene, pile->key);
        } else {
            pile_detach_all(scene, pile);
            release_landed(scene, pile->key);
        }
        pile_free(pile);
        scene->piles[i] = scene->piles[scene->pile_count - 1];
        scene->pile_count--;
    }
}
