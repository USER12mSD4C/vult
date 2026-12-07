#include "shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/inotify.h>
#include <libgen.h>
#include <time.h>
#include <math.h>
#include <limits.h>

static int32_t clamp_i32(int64_t v);
static double clampd(double v, double lo, double hi);

static char *dup_str(const char *s) {
    return s ? strdup(s) : NULL;
}

static void refs_clear_node(lua_State *L, struct node_spec *n) {
    if (!L) {
        return;
    }
    if (n->click_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->click_ref);
        n->click_ref = LUA_NOREF;
    }
    if (n->scroll_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->scroll_ref);
        n->scroll_ref = LUA_NOREF;
    }
    if (n->style_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->style_ref);
        n->style_ref = LUA_NOREF;
    }
    if (n->data_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->data_ref);
        n->data_ref = LUA_NOREF;
    }
    if (n->hover_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->hover_ref);
        n->hover_ref = LUA_NOREF;
    }
}

static void node_spec_clear(lua_State *L, struct node_spec *n) {
    refs_clear_node(L, n);
    free(n->cmd);
    n->cmd = NULL;
}

static void spec_set_free(lua_State *L, struct scene_spec *specs, int count) {
    if (!specs) {
        return;
    }
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < specs[i].count; j++) {
            node_spec_clear(L, &specs[i].nodes[j]);
        }
        free(specs[i].nodes);
    }
    free(specs);
}

static int spec_set_reserve(struct scene_spec **specs, int *capacity, int need) {
    if (need <= *capacity) {
        return 0;
    }
    int cap = *capacity > 0 ? *capacity : 4;
    while (cap < need) {
        cap *= 2;
    }
    struct scene_spec *p = realloc(*specs, (size_t)cap * sizeof(*p));
    if (!p) {
        return -1;
    }
    memset(p + *capacity, 0, (size_t)(cap - *capacity) * sizeof(*p));
    *specs = p;
    *capacity = cap;
    return 0;
}

static struct node_spec *spec_node_add(struct scene_spec *spec) {
    if (spec->count >= spec->capacity) {
        int cap = spec->capacity > 0 ? spec->capacity * 2 : 8;
        if (cap > MAX_NODES) {
            cap = MAX_NODES;
        }
        struct node_spec *p = realloc(spec->nodes, (size_t)cap * sizeof(*p));
        if (!p) {
            return NULL;
        }
        memset(p + spec->count, 0, (size_t)(cap - spec->count) * sizeof(*p));
        spec->nodes = p;
        spec->capacity = cap;
    }
    struct node_spec *n = &spec->nodes[spec->count];
    memset(n, 0, sizeof(*n));
    return n;
}

static void timeout_min(int *timeout, int64_t dt) {
    if (dt < 0) {
        dt = 0;
    }
    if (dt > INT32_MAX) {
        dt = INT32_MAX;
    }
    if (*timeout < 0 || (int)dt < *timeout) {
        *timeout = (int)dt;
    }
}

static uint32_t parse_color(const char *s) {
    size_t len = strlen(s);
    uint32_t r = 255, g = 255, b = 255, a = 255;

    if (s[0] != '#') {
        return 0xffffffff;
    }

    if (len == 7) {
        sscanf(s + 1, "%2x%2x%2x", &r, &g, &b);
    } else if (len == 9) {
        sscanf(s + 1, "%2x%2x%2x%2x", &r, &g, &b, &a);
    } else {
        return 0xffffffff;
    }

    return (r << 24) | (g << 16) | (b << 8) | a;
}

static int parse_shape(const char *s) {
    if (!s) {
        return SHAPE_RECT;
    }

    if (strcmp(s, "ellipse") == 0) {
        return SHAPE_ELLIPSE;
    }

    if (strcmp(s, "triangle") == 0) {
        return SHAPE_TRIANGLE;
    }

    if (strcmp(s, "image") == 0) {
        return SHAPE_IMAGE;
    }

    if (strcmp(s, "text") == 0) {
        return SHAPE_TEXT;
    }

    if (strcmp(s, "progress") == 0) {
        return SHAPE_PROGRESS;
    }

    return SHAPE_RECT;
}

static int parse_val(lua_State *L, int idx, struct val *v) {
    memset(v, 0, sizeof(*v));

    if (lua_isnumber(L, idx)) {
        double d = lua_tonumber(L, idx);
        d = clampd(d, -1000000.0, 1000000.0);
        v->pct = false;
        v->i = (int32_t)d;
        v->off = 0;
        v->is_auto = false;
        return 0;
    }

    if (lua_isstring(L, idx)) {
        const char *s = lua_tostring(L, idx);
        const char *pct = strchr(s, '%');

        if (strcmp(s, "auto") == 0) {
            v->is_auto = true;
            v->pct = false;
            v->i = 0;
            v->off = 0;
            return 0;
        }

        if (pct) {
            char *end = NULL;
            double d = strtod(s, &end);

            if (end == s) {
                d = 0.0;
            }

            v->pct = true;
            v->f = clampd(d, -1000.0, 1000.0) / 100.0;
            v->off = clamp_i32(strtol(pct + 1, NULL, 10));
            v->i = 0;
            v->is_auto = false;
            return 0;
        }

        v->pct = false;
        v->i = clamp_i32(strtol(s, NULL, 10));
        v->off = 0;
        v->is_auto = false;
        return 0;
    }

    return -1;
}

static void default_val(struct val *v, bool full) {
    v->pct = full;
    v->f = 1.0f;
    v->i = 0;
    v->off = 0;
    v->is_auto = false;
}

static void parse_style_fields(lua_State *L, int idx, struct style *st) {
    lua_getfield(L, idx, "color");
    const char *color = lua_tostring(L, -1);
    if (color) {
        st->color = parse_color(color);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "border_color");
    const char *bc = lua_tostring(L, -1);
    if (bc) {
        st->border_color = parse_color(bc);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "radius");
    if (lua_isnumber(L, -1)) {
        st->radius = (int32_t)lua_tointeger(L, -1);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "border");
    if (lua_isnumber(L, -1)) {
        st->border = (int32_t)lua_tointeger(L, -1);
    }
    lua_pop(L, 1);
}

static void copy_str(char *dst, const char *src, size_t size) {
    if (size == 0) {
        return;
    }

    if (!src) {
        dst[0] = '\0';
        return;
    }

    size_t n = strlen(src);

    if (n >= size) {
        n = size - 1;
    }

    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int32_t clamp_i32(int64_t v) {
    if (v > INT32_MAX) {
        return INT32_MAX;
    }

    if (v < INT32_MIN) {
        return INT32_MIN;
    }

    return (int32_t)v;
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) {
        return lo;
    }

    if (v > hi) {
        return hi;
    }

    return v;
}

static int32_t clamp_i32_range(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) {
        return lo;
    }

    if (v > hi) {
        return hi;
    }

    return v;
}

static double clampd(double v, double lo, double hi) {
    if (v < lo) {
        return lo;
    }

    if (v > hi) {
        return hi;
    }

    return v;
}

static int32_t roundf_i32(float v) {
    return (int32_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
}

static int parse_easing(const char *s) {
    if (!s) {
        return EASE_SMOOTH;
    }

    if (strcmp(s, "linear") == 0) {
        return EASE_LINEAR;
    }

    if (strcmp(s, "smooth") == 0 || strcmp(s, "smoothstep") == 0) {
        return EASE_SMOOTH;
    }

    if (strcmp(s, "ease_in_out") == 0 || strcmp(s, "ease-in-out") == 0) {
        return EASE_EASE_IN_OUT;
    }

    if (strcmp(s, "spring") == 0) {
        return EASE_SPRING;
    }

    return EASE_SMOOTH;
}

static int parse_drawer(const char *s) {
    if (!s) {
        return DRAWER_NONE;
    }

    if (strcmp(s, "horizontal") == 0 || strcmp(s, "h") == 0) {
        return DRAWER_HORIZONTAL;
    }

    if (strcmp(s, "vertical") == 0 || strcmp(s, "v") == 0) {
        return DRAWER_VERTICAL;
    }

    return DRAWER_NONE;
}

static int parse_side(const char *s) {
    if (!s) {
        return POPUP_BOTTOM;
    }

    if (strcmp(s, "top") == 0) {
        return POPUP_TOP;
    }

    if (strcmp(s, "left") == 0) {
        return POPUP_LEFT;
    }

    if (strcmp(s, "right") == 0) {
        return POPUP_RIGHT;
    }

    return POPUP_BOTTOM;
}

static void tooltip_defaults(struct tooltip_spec *t) {
    memset(t, 0, sizeof(*t));
    t->delay = 500;
    copy_str(t->font, "monospace", FONT_LEN);
    t->size = 14;
    t->padding = 6;
    t->max_width = 320;
    t->color = 0xe8e8f0ff;
    t->background = 0x12121aff;
    t->border_color = 0x2a2a35ff;
    t->border = 1;
    t->radius = 8;
    t->offset_x = 12;
    t->offset_y = 18;
}

static void parse_tooltip_spec(lua_State *L, int idx, struct tooltip_spec *t) {
    lua_getfield(L, idx, "delay");
    if (lua_isnumber(L, -1)) {
        t->delay = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 10000);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "font");
    const char *font = lua_tostring(L, -1);
    if (font) {
        copy_str(t->font, font, FONT_LEN);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "size");
    if (lua_isnumber(L, -1)) {
        t->size = clamp_i32_range((int32_t)lua_tointeger(L, -1), 1, 256);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "padding");
    if (lua_isnumber(L, -1)) {
        t->padding = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 128);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "max_width");
    if (lua_isnumber(L, -1)) {
        t->max_width = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 4096);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "color");
    const char *color = lua_tostring(L, -1);
    if (color) {
        t->color = parse_color(color);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "background");
    const char *bg = lua_tostring(L, -1);
    if (bg) {
        t->background = parse_color(bg);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "border_color");
    const char *bc = lua_tostring(L, -1);
    if (bc) {
        t->border_color = parse_color(bc);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "border");
    if (lua_isnumber(L, -1)) {
        t->border = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 64);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "radius");
    if (lua_isnumber(L, -1)) {
        t->radius = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 256);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "offset_x");
    if (lua_isnumber(L, -1)) {
        t->offset_x = clamp_i32_range((int32_t)lua_tointeger(L, -1), -4096, 4096);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "offset_y");
    if (lua_isnumber(L, -1)) {
        t->offset_y = clamp_i32_range((int32_t)lua_tointeger(L, -1), -4096, 4096);
    }
    lua_pop(L, 1);
}

static float parse_fraction_text(const char *text) {
    if (!text || !text[0]) {
        return -1.0f;
    }

    const char *p = text;

    while (*p) {
        if ((*p >= '0' && *p <= '9') || *p == '.') {
            break;
        }
        p++;
    }

    if (!*p) {
        return -1.0f;
    }

    char *end = NULL;
    double v = strtod(p, &end);

    if (end == p) {
        return -1.0f;
    }

    while (*end == ' ' || *end == '\t') {
        end++;
    }

    if (*end == '%') {
        v /= 100.0;
    } else if (v > 1.0) {
        return -1.0f;
    }

    return clampf((float)v, 0.0f, 1.0f);
}

static float ease_value(int easing, float t) {
    t = clampf(t, 0.0f, 1.0f);

    if (easing == EASE_LINEAR) {
        return t;
    }

    if (easing == EASE_EASE_IN_OUT) {
        if (t < 0.5f) {
            return 2.0f * t * t;
        }

        float f = 2.0f - 2.0f * t;
        return 1.0f - (f * f) * 0.5f;
    }

    if (easing == EASE_SPRING) {
        float x = 1.0f - expf(-6.0f * t) * cosf(12.0f * t);
        return clampf(x, 0.0f, 1.2f);
    }

    return t * t * (3.0f - 2.0f * t);
}

static void anim_begin(struct anim_channel *a, const float *target, uint32_t mask, int64_t now) {
    memcpy(a->from, a->cur, sizeof(a->from));
    memcpy(a->to, a->cur, sizeof(a->to));

    for (int i = 0; i < ANIM_FLOATS; i++) {
        if (mask & (1u << i)) {
            a->to[i] = target[i];
        }
    }

    a->mask = mask;
    a->start = now;
    a->active = 1;

    if (a->duration <= 0) {
        memcpy(a->cur, a->to, sizeof(a->cur));
        a->active = 0;
    }
}

static int anim_advance(struct anim_channel *a, int64_t now) {
    if (!a->active) {
        return 0;
    }

    int64_t dt = now - a->start;

    if (dt < 0) {
        dt = 0;
    }

    if (a->duration <= 0 || dt >= a->duration) {
        memcpy(a->cur, a->to, sizeof(a->cur));
        a->active = 0;
        return 1;
    }

    float t = (float)dt / (float)a->duration;
    float e = ease_value(a->easing, t);

    for (int i = 0; i < ANIM_FLOATS; i++) {
        if (a->mask & (1u << i)) {
            a->cur[i] = a->from[i] + (a->to[i] - a->from[i]) * e;
        }
    }

    return 1;
}

static int32_t eval_val(const struct val *v, int32_t parent_size) {
    if (v->is_auto) {
        return 0;
    }

    if (v->pct) {
        double d = (double)parent_size * v->f + (double)v->off;
        d = clampd(d, -1000000.0, 1000000.0);
        return (int32_t)(d >= 0.0 ? d + 0.5 : d - 0.5);
    }

    return v->i;
}

static void scene_measure(struct shell *shell, struct output *output) {
    double s = output->fscale > 0.0 ? output->fscale : 1.0;

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        if (n->shape != SHAPE_TEXT || !n->measure_dirty) {
            continue;
        }

        int32_t size_px = (int32_t)(n->font_size * s + 0.5);
        size_px = clamp_i32_range(size_px, 1, 4096);

        int32_t asc = 0;
        int32_t desc = 0;
        int32_t wpx = render_measure_text(shell, n->font, size_px, n->text, &asc, &desc);

        n->tw = (int32_t)((double)wpx / s + 0.5);
        n->th = (int32_t)((double)(asc - desc) / s + 0.5);
        n->asc = (int32_t)((double)asc / s + 0.5);

        if (n->w_auto) {
            n->rw = n->tw > n->min_w ? n->tw : n->min_w;
        }

        if (n->h_auto) {
            n->rh = n->th > n->min_h ? n->th : n->min_h;
        }

        n->measure_dirty = 0;
    }
}

static void apply_geom_values(struct node *n) {
    n->rx = roundf_i32(n->geom_anim.cur[ANIM_X]);
    n->ry = roundf_i32(n->geom_anim.cur[ANIM_Y]);
    n->rw = roundf_i32(n->geom_anim.cur[ANIM_W]);
    n->rh = roundf_i32(n->geom_anim.cur[ANIM_H]);

    if (n->rw < 0) {
        n->rw = 0;
    }

    if (n->rh < 0) {
        n->rh = 0;
    }
}

static void set_static_geom_float(struct node *n, const float *t) {
    memcpy(n->geom_anim.cur, t, sizeof(n->geom_anim.cur));
    memcpy(n->geom_anim.from, t, sizeof(n->geom_anim.from));
    memcpy(n->geom_anim.to, t, sizeof(n->geom_anim.to));
    n->geom_anim.mask = 0;
    n->geom_anim.active = 0;
}

static void set_static_geom_int(struct node *n, int32_t x, int32_t y, int32_t w, int32_t h, float opacity) {
    float t[ANIM_FLOATS];
    memset(t, 0, sizeof(t));
    t[ANIM_X] = (float)x;
    t[ANIM_Y] = (float)y;
    t[ANIM_W] = (float)w;
    t[ANIM_H] = (float)h;
    t[ANIM_OPACITY] = opacity;
    set_static_geom_float(n, t);
}

static void clamp_popup_rect(int32_t *x, int32_t *y, int32_t *w, int32_t *h, int32_t sw, int32_t sh) {
    if (sw <= 0) {
        sw = 1;
    }

    if (sh <= 0) {
        sh = 1;
    }

    if (*w > sw) {
        *w = sw;
    }

    if (*h > sh) {
        *h = sh;
    }

    if (*x < 0) {
        *x = 0;
    }

    if (*y < 0) {
        *y = 0;
    }

    if (*x + *w > sw) {
        *x = sw - *w;
    }

    if (*y + *h > sh) {
        *y = sh - *h;
    }

    if (*x < 0) {
        *x = 0;
    }

    if (*y < 0) {
        *y = 0;
    }
}

static void popup_target(struct output *output, struct node *n, int open, float *t) {
    memset(t, 0, sizeof(float) * ANIM_FLOATS);

    int32_t w = n->open_w > 0 ? n->open_w : 1;
    int32_t h = n->open_h > 0 ? n->open_h : 1;
    int32_t x = 0;
    int32_t y = 0;

    struct node *a = NULL;

    if (n->anchor >= 0 && n->anchor < output->node_count) {
        a = &output->nodes[n->anchor];
    }

    if (a) {
        int32_t ax = a->rx;
        int32_t ay = a->ry;
        int32_t aw = a->rw;
        int32_t ah = a->rh;

        /* Bar text updates constantly shift packed siblings, so an anchor's
           position changes while the popup is open. Freeze it at the spot it
           had when the popup opened. */
        if (n->anchor_locked) {
            ax = n->anchor_x;
            ay = n->anchor_y;
            aw = n->anchor_w;
            ah = n->anchor_h;
        }

        switch (n->side) {
        case POPUP_TOP:
            x = ax + (aw - w) / 2;
            y = ay - h - n->offset;
            break;
        case POPUP_LEFT:
            x = ax - w - n->offset;
            y = ay + (ah - h) / 2;
            break;
        case POPUP_RIGHT:
            x = ax + aw + n->offset;
            y = ay + (ah - h) / 2;
            break;
        default:
            x = ax + (aw - w) / 2;
            y = ay + ah + n->offset;
            break;
        }
    } else {
        int32_t sw = output->width > 0 ? output->width : 1;
        int32_t sh = output->height > 0 ? output->height : 1;
        x = eval_val(&n->vx, sw);
        y = eval_val(&n->vy, sh);
    }

    if (!open) {
        switch (n->side) {
        case POPUP_TOP:
            y += n->closed_offset;
            break;
        case POPUP_LEFT:
            x += n->closed_offset;
            break;
        case POPUP_RIGHT:
            x -= n->closed_offset;
            break;
        default:
            y -= n->closed_offset;
            break;
        }
    }

    int32_t sw;
    int32_t sh;

    if (n->reserve) {
        sw = output->reserve_width > 0 ? output->reserve_width : output->width;
        sh = output->reserve_height > 0 ? output->reserve_height : output->height;
    } else {
        y -= output->exclusive_zone;
        sw = output->width > 0 ? output->width : 1;
        sh = output->height > 0 ? output->height : 1;
    }

    if (sw <= 0) {
        sw = 1;
    }

    if (sh <= 0) {
        sh = 1;
    }

    if (w > sw) {
        w = sw;
    }

    if (h > sh) {
        h = sh;
    }

    int32_t mx = n->margin;
    int32_t my = n->margin;

    if (mx * 2 > sw - w) {
        mx = 0;
    }
    if (my * 2 > sh - h) {
        my = 0;
    }

    if (x < mx) {
        x = mx;
    }

    if (x + w > sw - mx) {
        x = sw - mx - w;
    }

    if (x < 0) {
        x = 0;
    }

    if (y + h > sh - my) {
        y = sh - my - h;
    }

    if (y < 0) {
        y = 0;
    }

    t[ANIM_X] = (float)x;
    t[ANIM_Y] = (float)y;
    t[ANIM_W] = (float)w;
    t[ANIM_H] = (float)h;
    t[ANIM_OPACITY] = open ? 1.0f : 0.0f;
}

static void scene_pack_pass(struct output *output) {
    for (int pi = -1; pi < output->node_count; pi++) {
        int32_t prx = 0;
        int32_t prw = 0;

        if (pi >= 0) {
            prx = output->nodes[pi].rx;
            prw = output->nodes[pi].rw;
        }

        for (int g = PACK_LEFT; g <= PACK_CENTER; g++) {
            int idxs[MAX_NODES];
            int m = 0;
            int32_t W = 0;

            for (int k = 0; k < output->node_count && m < MAX_NODES; k++) {
                struct node *c = &output->nodes[k];

                if (c->parent != pi || c->pack != g) {
                    continue;
                }

                if (c->popup || !c->visible || c->rw <= 0) {
                    continue;
                }

                if (m > 0) {
                    W += output->nodes[idxs[m - 1]].gap;
                }

                W += c->rw;
                idxs[m++] = k;
            }

            if (m == 0) {
                continue;
            }

            if (pi < 0) {
                prw = output->nodes[idxs[0]].reserve && output->reserve_width > 0 ?
                      output->reserve_width : output->width;
                if (prw <= 0) {
                    prw = 1;
                }
            }

            int32_t inset = eval_val(&output->nodes[idxs[0]].vx, prw);
            int32_t cur;

            if (g == PACK_LEFT) {
                cur = prx + inset;
            } else if (g == PACK_RIGHT) {
                cur = prx + prw - W - inset;
            } else {
                cur = prx + (prw - W) / 2;
            }

            for (int q = 0; q < m; q++) {
                struct node *c = &output->nodes[idxs[q]];

                if (q > 0) {
                    cur += output->nodes[idxs[q - 1]].gap;
                }

                c->rx = cur;

                if (!(c->geom_anim.mask & (1u << ANIM_X))) {
                    c->geom_anim.cur[ANIM_X] = (float)cur;
                    c->geom_anim.from[ANIM_X] = (float)cur;
                    c->geom_anim.to[ANIM_X] = (float)cur;
                }

                cur += c->rw;
            }
        }
    }
}

static void scene_text_align(struct output *output) {
    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        if (n->shape != SHAPE_TEXT) {
            continue;
        }

        if (n->align_h == ALIGN_CENTER) {
            n->tx = n->rx + (n->rw - n->tw) / 2;
        } else if (n->align_h == ALIGN_RIGHT) {
            n->tx = n->rx + n->rw - n->tw;
        } else {
            n->tx = n->rx;
        }

        if (n->align_v == ALIGN_TOP) {
            n->ty = n->ry;
        } else if (n->align_v == ALIGN_BOTTOM) {
            n->ty = n->ry + n->rh - n->th;
        } else {
            n->ty = n->ry + (n->rh - n->th) / 2;
        }
    }
}

static void scene_layout_base(struct shell *shell, struct output *output) {
    scene_measure(shell, output);

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];
        int32_t px = 0;
        int32_t py = 0;
        int32_t pw = 1;
        int32_t ph = 1;

        if (n->parent >= 0 && n->parent < output->node_count) {
            struct node *p = &output->nodes[n->parent];
            px = p->rx;
            py = p->ry;
            pw = p->rw;
            ph = p->rh;
        } else if (n->reserve) {
            pw = output->reserve_width > 0 ? output->reserve_width : output->width;
            ph = output->reserve_height > 0 ? output->reserve_height : output->height;
        } else {
            pw = output->width;
            ph = output->height;
        }

        if (pw <= 0) {
            pw = 1;
        }

        if (ph <= 0) {
            ph = 1;
        }

        int32_t x = px + eval_val(&n->vx, pw);
        int32_t y = py + eval_val(&n->vy, ph);
        int32_t w = n->w_auto ? n->tw : eval_val(&n->vw, pw);
        int32_t h = n->h_auto ? n->th : eval_val(&n->vh, ph);

        if (w < n->min_w) {
            w = n->min_w;
        }

        if (h < n->min_h) {
            h = n->min_h;
        }

        if (w < 0) {
            w = 0;
        }

        if (h < 0) {
            h = 0;
        }

        n->rx = x;
        n->ry = y;
        n->rw = w;
        n->rh = h;
    }

    scene_pack_pass(output);
    scene_text_align(output);
}

static void scene_layout_full(struct shell *shell, struct output *output) {
    scene_measure(shell, output);

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        if (n->popup) {
            continue;
        }

        if (n->geom_anim.active) {
            continue;
        }

        int32_t px = 0;
        int32_t py = 0;
        int32_t pw = 1;
        int32_t ph = 1;

        if (n->parent >= 0 && n->parent < output->node_count) {
            struct node *p = &output->nodes[n->parent];
            px = p->rx;
            py = p->ry;
            pw = p->rw;
            ph = p->rh;
        } else if (n->reserve) {
            pw = output->reserve_width > 0 ? output->reserve_width : output->width;
            ph = output->reserve_height > 0 ? output->reserve_height : output->height;
        } else {
            pw = output->width;
            ph = output->height;
        }

        if (pw <= 0) {
            pw = 1;
        }

        if (ph <= 0) {
            ph = 1;
        }

        int32_t x = px + eval_val(&n->vx, pw);
        int32_t y = py + eval_val(&n->vy, ph);
        int32_t w = n->w_auto ? n->tw : eval_val(&n->vw, pw);
        int32_t h = n->h_auto ? n->th : eval_val(&n->vh, ph);

        if (n->drawer == DRAWER_HORIZONTAL) {
            w = n->open ? n->open_w : n->closed_w;
            h = n->open_h;
        } else if (n->drawer == DRAWER_VERTICAL) {
            w = n->open_w;
            h = n->open ? n->open_h : n->closed_h;
        }

        if (w < n->min_w && n->drawer == DRAWER_NONE) {
            w = n->min_w;
        }

        if (h < n->min_h && n->drawer == DRAWER_NONE) {
            h = n->min_h;
        }

        if (w < 0) {
            w = 0;
        }

        if (h < 0) {
            h = 0;
        }

        n->rx = x;
        n->ry = y;
        n->rw = w;
        n->rh = h;
        set_static_geom_int(n, x, y, w, h, 1.0f);
    }

    scene_pack_pass(output);
    scene_text_align(output);

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        if (!n->popup) {
            continue;
        }

        if (n->geom_anim.active) {
            continue;
        }

        float t[ANIM_FLOATS];
        popup_target(output, n, n->open, t);
        set_static_geom_float(n, t);
        apply_geom_values(n);
    }
}

static void scene_setup_anim_node(struct output *output, struct node *n) {
    (void)output;
    float t[ANIM_FLOATS];

    memset(t, 0, sizeof(t));
    style_to_floats(&n->styles[STATE_BASE], t);
    memcpy(n->style_anim.cur, t, sizeof(n->style_anim.cur));
    memcpy(n->style_anim.from, t, sizeof(n->style_anim.from));
    memcpy(n->style_anim.to, t, sizeof(n->style_anim.to));
    n->style_anim.duration = n->style_duration;
    n->style_anim.easing = n->style_easing;
    n->style_anim.mask = ANIM_MASK_STYLE;
    n->style_anim.active = 0;

    memset(t, 0, sizeof(t));
    t[ANIM_X] = (float)n->rx;
    t[ANIM_Y] = (float)n->ry;
    t[ANIM_W] = (float)n->rw;
    t[ANIM_H] = (float)n->rh;
    t[ANIM_OPACITY] = 1.0f;
    memcpy(n->geom_anim.cur, t, sizeof(n->geom_anim.cur));
    memcpy(n->geom_anim.from, t, sizeof(n->geom_anim.from));
    memcpy(n->geom_anim.to, t, sizeof(n->geom_anim.to));
    n->geom_anim.duration = n->geom_duration;
    n->geom_anim.easing = n->geom_easing;
    n->geom_anim.mask = 0;
    n->geom_anim.active = 0;

    memset(t, 0, sizeof(t));
    t[ANIM_FRACTION] = n->fraction;
    memcpy(n->frac_anim.cur, t, sizeof(n->frac_anim.cur));
    memcpy(n->frac_anim.from, t, sizeof(n->frac_anim.from));
    memcpy(n->frac_anim.to, t, sizeof(n->frac_anim.to));
    n->frac_anim.duration = n->geom_duration;
    n->frac_anim.easing = n->geom_easing;
    n->frac_anim.mask = ANIM_MASK_FRACTION;
    n->frac_anim.active = 0;

    memset(t, 0, sizeof(t));
    t[ANIM_FADE] = 1.0f;
    memcpy(n->fade_anim.cur, t, sizeof(n->fade_anim.cur));
    memcpy(n->fade_anim.from, t, sizeof(n->fade_anim.from));
    memcpy(n->fade_anim.to, t, sizeof(n->fade_anim.to));
    n->fade_anim.duration = n->geom_duration;
    n->fade_anim.easing = EASE_SMOOTH;
    n->fade_anim.mask = ANIM_MASK_FADE;
    n->fade_anim.active = 0;

    n->open_w = n->rw;
    n->open_h = n->rh;

    if (n->closed_w < 0) {
        n->closed_w = 0;
    }

    if (n->closed_h < 0) {
        n->closed_h = 0;
    }

    n->closing = 0;
    n->eff_alpha = 1.0f;
    n->style_dirty = 0;
    n->visible = n->open || (n->popup == 0 && n->drawer == DRAWER_NONE);
}

static void scene_setup_anim(struct output *output) {
    for (int i = 0; i < output->node_count; i++) {
        scene_setup_anim_node(output, &output->nodes[i]);
    }
}

static void scene_refresh_styles(struct shell *shell, struct output *output, struct node *n) {
    for (int s = 0; s < 3; s++) {
        n->styles[s] = n->base_styles[s];
    }

    if (!shell->lua || n->style_ref == LUA_NOREF) {
        n->style_dirty = 1;
        return;
    }

    for (int s = 0; s < 3; s++) {
        lua_rawgeti(shell->lua, LUA_REGISTRYINDEX, n->style_ref);
        lua_pushstring(shell->lua, output->name);
        lua_pushstring(shell->lua, n->name);
        lua_pushinteger(shell->lua, s);
        lua_pushstring(shell->lua, n->text);
        lua_pushnumber(shell->lua, n->fraction);

        if (lua_pcall(shell->lua, 5, 1, 0) == LUA_OK) {
            if (lua_istable(shell->lua, -1)) {
                parse_style_fields(shell->lua, -1, &n->styles[s]);
            }
            lua_pop(shell->lua, 1);
        } else {
            fprintf(stderr, "vult-overlay: on_style: %s\n", lua_tostring(shell->lua, -1));
            lua_pop(shell->lua, 1);
        }
    }

    n->style_dirty = 1;
}

static void scene_sync_style_anim(struct shell *shell, struct output *output, struct node *n, int64_t now) {
    (void)shell;

    if (!n->style_dirty) {
        return;
    }

    float t[ANIM_FLOATS];
    memset(t, 0, sizeof(t));
    style_to_floats(&n->styles[n->state], t);

    int diff = 0;
    for (int i = 0; i < 10; i++) {
        if (fabsf(t[i] - n->style_anim.cur[i]) > 0.0001f) {
            diff = 1;
            break;
        }
    }

    if (!diff) {
        n->style_dirty = 0;

        /* The target equals the current style, but an earlier animation may
           still be running towards a stale target (fast hover in/out within
           one frame). Cancel it, otherwise the node stays stuck in it. */
        if (n->style_anim.active) {
            memcpy(n->style_anim.cur, t, sizeof(n->style_anim.cur));
            n->style_anim.active = 0;

            if (n->reserve) {
                output->reserve_dirty = true;
            } else {
                output->dirty = true;
            }
        }

        return;
    }

    n->style_anim.duration = n->style_duration;
    n->style_anim.easing = n->style_easing;
    anim_begin(&n->style_anim, t, ANIM_MASK_STYLE, now);
    n->style_dirty = 0;

    if (n->reserve) {
        output->reserve_dirty = true;
    } else {
        output->dirty = true;
    }
}

static void scene_mark_dirty(struct output *output, struct node *n) {
    if (n->reserve) {
        output->reserve_dirty = true;
        output->reserve_region_dirty = true;
    } else {
        output->dirty = true;
        output->region_dirty = true;
    }
}

int scene_node_visible(struct output *output, struct node *node) {
    struct node *n = node;
    int guard = 0;

    while (n && guard++ < MAX_NODES) {
        if (!n->visible) {
            return 0;
        }

        if (n->rw <= 0 || n->rh <= 0) {
            return 0;
        }

        if (n->geom_anim.cur[ANIM_OPACITY] <= 0.001f) {
            return 0;
        }

        if (n->fade_anim.cur[ANIM_FADE] <= 0.001f) {
            return 0;
        }

        if (n->parent < 0) {
            return 1;
        }

        if (n->parent >= output->node_count) {
            return 0;
        }

        n = &output->nodes[n->parent];
    }

    return 0;
}

static int parse_node(lua_State *L, int idx, struct scene_spec *spec, struct node_spec *n) {
    memset(n, 0, sizeof(*n));

    n->click_ref = LUA_NOREF;
    n->scroll_ref = LUA_NOREF;
    n->style_ref = LUA_NOREF;
    n->data_ref = LUA_NOREF;
    n->hover_ref = LUA_NOREF;
    n->parent = -1;
    n->shape = SHAPE_RECT;
    n->interactive = false;
    n->font_size = 16;
    n->align_h = ALIGN_LEFT;
    n->align_v = ALIGN_CENTER;
    n->interval = 0;
    n->is_stream = 0;
    n->anim_ms = 120;
    n->geom_anim_ms = 120;
    n->pack = PACK_NONE;
    n->gap = 8;
    n->min_w = 0;
    n->min_h = 0;
    n->reserve = 0;
    n->open = 1;
    n->popup = 0;
    n->drawer = DRAWER_NONE;
    n->side = POPUP_BOTTOM;
    n->offset = 8;
    n->closed_offset = 12;
    n->margin = 0;
    n->closed_w = 0;
    n->closed_h = 0;
    n->style_easing = EASE_SMOOTH;
    n->geom_easing = EASE_SMOOTH;
    n->fraction = 0.0f;
    n->fraction_auto = 0;

    lua_getfield(L, idx, "type");
    const char *type = lua_tostring(L, -1);
    lua_pop(L, 1);

    if (!type) {
        fprintf(stderr, "vult-overlay: node without type\n");
        return -1;
    }

    n->shape = parse_shape(type);
    n->fraction_auto = (n->shape == SHAPE_PROGRESS);

    lua_getfield(L, idx, "name");
    const char *name = lua_tostring(L, -1);
    if (name) {
        copy_str(n->name, name, NAME_LEN);
    } else {
        snprintf(n->name, NAME_LEN, "node%d", spec->count);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "parent");
    const char *parent = lua_tostring(L, -1);
    if (parent) {
        for (int i = 0; i < spec->count; i++) {
            if (strcmp(spec->nodes[i].name, parent) == 0) {
                n->parent = i;
                break;
            }
        }
        if (n->parent < 0) {
            fprintf(stderr, "vult-overlay: unknown parent %s\n", parent);
            lua_pop(L, 1);
            return -1;
        }
    }
    lua_pop(L, 1);

    default_val(&n->x, false);
    default_val(&n->y, false);
    default_val(&n->w, true);
    default_val(&n->h, true);

    lua_getfield(L, idx, "x");
    if (!lua_isnil(L, -1) && parse_val(L, -1, &n->x) < 0) {
        lua_pop(L, 1);
        return -1;
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "y");
    if (!lua_isnil(L, -1) && parse_val(L, -1, &n->y) < 0) {
        lua_pop(L, 1);
        return -1;
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "w");
    if (!lua_isnil(L, -1) && parse_val(L, -1, &n->w) < 0) {
        lua_pop(L, 1);
        return -1;
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "h");
    if (!lua_isnil(L, -1) && parse_val(L, -1, &n->h) < 0) {
        lua_pop(L, 1);
        return -1;
    }
    lua_pop(L, 1);

    n->styles[0].color = 0xffffffff;
    n->styles[0].border_color = 0x00000000;
    n->styles[0].radius = 0;
    n->styles[0].border = 0;
    parse_style_fields(L, idx, &n->styles[0]);

    n->styles[1] = n->styles[0];
    lua_getfield(L, idx, "hover");
    if (lua_istable(L, -1)) {
        parse_style_fields(L, -1, &n->styles[1]);
    }
    lua_pop(L, 1);

    n->styles[2] = n->styles[0];
    lua_getfield(L, idx, "press");
    if (lua_istable(L, -1)) {
        parse_style_fields(L, -1, &n->styles[2]);
    }
    lua_pop(L, 1);

    n->text[0] = '\0';
    lua_getfield(L, idx, "text");
    const char *text = lua_tostring(L, -1);
    if (text) {
        copy_str(n->text, text, TEXT_LEN);
    }
    lua_pop(L, 1);

    n->font[0] = '\0';
    lua_getfield(L, idx, "font");
    const char *font = lua_tostring(L, -1);
    if (font) {
        copy_str(n->font, font, FONT_LEN);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "size");
    if (lua_isnumber(L, -1)) {
        n->font_size = clamp_i32_range((int32_t)lua_tointeger(L, -1), 1, 256);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "align_h");
    const char *ah = lua_tostring(L, -1);
    if (ah) {
        if (strcmp(ah, "center") == 0) {
            n->align_h = ALIGN_CENTER;
        } else if (strcmp(ah, "right") == 0) {
            n->align_h = ALIGN_RIGHT;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "align_v");
    const char *av = lua_tostring(L, -1);
    if (av) {
        if (strcmp(av, "top") == 0) {
            n->align_v = ALIGN_TOP;
        } else if (strcmp(av, "bottom") == 0) {
            n->align_v = ALIGN_BOTTOM;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "interactive");
    n->interactive = lua_toboolean(L, -1);
    lua_pop(L, 1);

    n->image[0] = '\0';
    lua_getfield(L, idx, "image");
    const char *image = lua_tostring(L, -1);
    if (image) {
        if (image[0] == '~' && image[1] == '/') {
            const char *home = getenv("HOME");
            if (home) {
                snprintf(n->image, IMAGE_LEN, "%s%s", home, image + 1);
            } else {
                copy_str(n->image, image, IMAGE_LEN);
            }
        } else {
            copy_str(n->image, image, IMAGE_LEN);
        }
    }
    lua_pop(L, 1);

    n->cmd = NULL;
    lua_getfield(L, idx, "exec");
    const char *ex = lua_tostring(L, -1);
    if (ex && ex[0]) {
        n->cmd = dup_str(ex);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "stream");
    const char *sm = lua_tostring(L, -1);
    if (sm && sm[0]) {
        free(n->cmd);
        n->cmd = dup_str(sm);
        n->is_stream = 1;
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "interval");
    if (lua_isnumber(L, -1)) {
        n->interval = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 86400000);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "anim");
    if (lua_isnumber(L, -1)) {
        n->anim_ms = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 10000);
        n->geom_anim_ms = n->anim_ms;
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "geom_anim");
    if (lua_isnumber(L, -1)) {
        n->geom_anim_ms = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 10000);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "easing");
    const char *ez = lua_tostring(L, -1);
    if (ez) {
        n->geom_easing = parse_easing(ez);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "style_easing");
    const char *sez = lua_tostring(L, -1);
    if (sez) {
        n->style_easing = parse_easing(sez);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "pack");
    const char *pk = lua_tostring(L, -1);
    if (pk) {
        if (strcmp(pk, "left") == 0) {
            n->pack = PACK_LEFT;
        } else if (strcmp(pk, "right") == 0) {
            n->pack = PACK_RIGHT;
        } else if (strcmp(pk, "center") == 0) {
            n->pack = PACK_CENTER;
        }
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "gap");
    if (lua_isnumber(L, -1)) {
        n->gap = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 4096);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "min_w");
    if (lua_isnumber(L, -1)) {
        n->min_w = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 1000000);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "min_h");
    if (lua_isnumber(L, -1)) {
        n->min_h = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 1000000);
    }
    lua_pop(L, 1);

    n->tooltip[0] = '\0';
    lua_getfield(L, idx, "tooltip");
    const char *tip = lua_tostring(L, -1);
    if (tip) {
        copy_str(n->tooltip, tip, TEXT_LEN);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "reserve");
    n->reserve = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, idx, "popup");
    n->popup = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, idx, "drawer");
    const char *dr = lua_tostring(L, -1);
    if (dr) {
        n->drawer = parse_drawer(dr);
    }
    lua_pop(L, 1);

    int has_open = 0;
    lua_getfield(L, idx, "open");
    if (!lua_isnil(L, -1)) {
        n->open = lua_toboolean(L, -1);
        has_open = 1;
    }
    lua_pop(L, 1);

    if (!has_open && (n->popup || n->drawer != DRAWER_NONE)) {
        n->open = 0;
    }

    n->anchor[0] = '\0';
    lua_getfield(L, idx, "anchor");
    const char *anchor = lua_tostring(L, -1);
    if (anchor) {
        copy_str(n->anchor, anchor, NAME_LEN);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "side");
    const char *side = lua_tostring(L, -1);
    if (side) {
        n->side = parse_side(side);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "offset");
    if (lua_isnumber(L, -1)) {
        n->offset = clamp_i32_range((int32_t)lua_tointeger(L, -1), -4096, 4096);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "closed_offset");
    if (lua_isnumber(L, -1)) {
        n->closed_offset = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 4096);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "margin");
    if (lua_isnumber(L, -1)) {
        n->margin = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 4096);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "closed_w");
    if (lua_isnumber(L, -1)) {
        n->closed_w = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 1000000);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "closed_h");
    if (lua_isnumber(L, -1)) {
        n->closed_h = clamp_i32_range((int32_t)lua_tointeger(L, -1), 0, 1000000);
    }
    lua_pop(L, 1);

    lua_getfield(L, idx, "fraction");
    if (lua_isnumber(L, -1)) {
        n->fraction = clampf((float)lua_tonumber(L, -1), 0.0f, 1.0f);
        n->fraction_auto = 0;
    }
    lua_pop(L, 1);

    n->radius_top = n->styles[0].radius;
    lua_getfield(L, idx, "radius_top");
    if (lua_isnumber(L, -1)) {
        n->radius_top = clamp_i32_range((int32_t)lua_tointeger(L, -1), -256, 256);
    }
    lua_pop(L, 1);

    n->radius_bottom = n->styles[0].radius;
    lua_getfield(L, idx, "radius_bottom");
    if (lua_isnumber(L, -1)) {
        n->radius_bottom = clamp_i32_range((int32_t)lua_tointeger(L, -1), -256, 256);
    }
    lua_pop(L, 1);

    n->no_top_border = 0;
    lua_getfield(L, idx, "no_top_border");
    n->no_top_border = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, idx, "on_click");
    if (lua_isfunction(L, -1)) {
        n->click_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
        lua_pop(L, 1);
    }

    lua_getfield(L, idx, "on_scroll");
    if (lua_isfunction(L, -1)) {
        n->scroll_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
        lua_pop(L, 1);
    }

    lua_getfield(L, idx, "on_style");
    if (lua_isfunction(L, -1)) {
        n->style_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
        lua_pop(L, 1);
    }

    lua_getfield(L, idx, "on_data");
    if (lua_isfunction(L, -1)) {
        n->data_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
        lua_pop(L, 1);
    }

    lua_getfield(L, idx, "on_hover");
    if (lua_isfunction(L, -1)) {
        n->hover_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    } else {
        lua_pop(L, 1);
    }

    return 0;
}

static int parse_outputs(lua_State *L, struct scene_spec **specs, int *count, int *capacity) {
    lua_getfield(L, -1, "outputs");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return 0;
    }

    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        if (lua_type(L, -2) != LUA_TSTRING || !lua_istable(L, -1)) {
            lua_pop(L, 1);
            continue;
        }

        if (*count >= MAX_SPECS || spec_set_reserve(specs, capacity, *count + 1) < 0) {
            lua_pop(L, 1);
            break;
        }

        struct scene_spec *spec = &(*specs)[*count];
        memset(spec, 0, sizeof(*spec));
        copy_str(spec->key, lua_tostring(L, -2), NAME_LEN);
        spec->exclusive_zone = -2;

        lua_getfield(L, -1, "exclusive_zone");
        if (lua_isnumber(L, -1)) {
            spec->exclusive_zone = clamp_i32((int64_t)lua_tointeger(L, -1));
        } else if (lua_isstring(L, -1)) {
            const char *s = lua_tostring(L, -1);
            if (s && strcmp(s, "auto") == 0) {
                spec->exclusive_zone = -2;
            } else if (s && strcmp(s, "none") == 0) {
                spec->exclusive_zone = 0;
            } else if (s && strcmp(s, "ignore") == 0) {
                spec->exclusive_zone = -1;
            }
        }
        lua_pop(L, 1);

        lua_getfield(L, -1, "nodes");
        if (lua_istable(L, -1)) {
            int n = (int)lua_rawlen(L, -1);
            for (int i = 1; i <= n && spec->count < MAX_NODES; i++) {
                lua_rawgeti(L, -1, i);
                if (lua_istable(L, -1)) {
                    struct node_spec *ns = spec_node_add(spec);
                    if (!ns) {
                        lua_pop(L, 2);
                        (*count)++; /* let caller free the partial spec */
                        return -1;
                    }
                    if (parse_node(L, -1, spec, ns) == 0) {
                        spec->count++;
                    } else {
                        node_spec_clear(L, ns);
                        lua_pop(L, 2);
                        (*count)++; /* let caller free the partial spec */
                        return -1;
                    }
                }
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1);

        (*count)++;
        lua_pop(L, 1);
    }

    lua_pop(L, 1);
    return 0;
}

int scene_init(struct shell *shell) {
    const char *override = getenv("VULT_OVERLAY_CONFIG");
    const char *xdg = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");

    if (override) {
        snprintf(shell->config_path, sizeof(shell->config_path), "%s", override);
    } else if (xdg) {
        snprintf(shell->config_path, sizeof(shell->config_path), "%s/vult-overlay/config.lua", xdg);
    } else if (home) {
        snprintf(shell->config_path, sizeof(shell->config_path), "%s/.config/vult-overlay/config.lua", home);
    } else {
        fprintf(stderr, "vult-overlay: no config path\n");
        return -1;
    }

    char tmp[PATH_LEN];
    snprintf(tmp, sizeof(tmp), "%s", shell->config_path);
    char *dir = dirname(tmp);
    char tmp2[PATH_LEN];
    snprintf(tmp2, sizeof(tmp2), "%s", shell->config_path);
    char *base = basename(tmp2);
    copy_str(shell->config_name, base, NAME_LEN);

    shell->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (shell->inotify_fd < 0) {
        return -1;
    }

    shell->inotify_wd = inotify_add_watch(shell->inotify_fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO);
    if (shell->inotify_wd < 0) {
        fprintf(stderr, "vult-overlay: cannot watch %s\n", dir);
    }

    if (access(shell->config_path, R_OK) != 0) {
        fprintf(stderr, "vult-overlay: config not found: %s\n", shell->config_path);
    }

    return 0;
}

static struct shell *g_api_shell;

static struct node *api_find_node(const char *out_name, const char *node_name, struct output **outp) {
    for (int i = 0; i < g_api_shell->output_count; i++) {
        struct output *o = &g_api_shell->outputs[i];
        if (strcmp(o->name, out_name) != 0) {
            continue;
        }
        for (int k = 0; k < o->node_count; k++) {
            if (strcmp(o->nodes[k].name, node_name) == 0) {
                if (outp) {
                    *outp = o;
                }
                return &o->nodes[k];
            }
        }
    }
    return NULL;
}

static int api_exec(lua_State *L) {
    const char *cmd = lua_tostring(L, 1);
    if (!cmd || !cmd[0]) {
        return 0;
    }

    char *owned = dup_str(cmd);
    pid_t pid = fork();

    if (pid == 0) {
        setsid();
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) {
                close(devnull);
            }
        }
        long maxfd = sysconf(_SC_OPEN_MAX);
        if (maxfd < 0 || maxfd > 65536) {
            maxfd = 4096;
        }
        for (int fd = 3; fd < (int)maxfd; fd++) {
            close(fd);
        }
        execl("/bin/sh", "sh", "-c", owned, (char *)NULL);
        _exit(127);
    }

    free(owned);
    return 0;
}

static int api_set_text(lua_State *L) {
    const char *out = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    const char *txt = lua_tostring(L, 3);
    struct output *o = NULL;
    struct node *n = out && nn ? api_find_node(out, nn, &o) : NULL;

    if (n && txt && o) {
        copy_str(n->text, txt, TEXT_LEN);
        scene_text_changed(g_api_shell, o, n);
    }

    return 0;
}

static int api_set_stream(lua_State *L) {
    const char *out = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    const char *cmd = lua_tostring(L, 3);
    struct output *o = NULL;
    struct node *n = out && nn ? api_find_node(out, nn, &o) : NULL;

    if (n && cmd && o) {
        free(n->cmd);
        n->cmd = dup_str(cmd);
        n->is_stream = 1;
        n->interval = 0;
        sources_sync_output(g_api_shell, o);
        scene_mark_dirty(o, n);
    }

    return 0;
}

static int api_set_open(lua_State *L) {
    const char *out = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    int open = lua_toboolean(L, 3);
    struct output *o = NULL;
    struct node *n = out && nn ? api_find_node(out, nn, &o) : NULL;

    if (n && o) {
        scene_set_open(g_api_shell, o, n, open);
    }

    return 0;
}

static int api_toggle(lua_State *L) {
    const char *out = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    struct output *o = NULL;
    struct node *n = out && nn ? api_find_node(out, nn, &o) : NULL;

    if (n && o) {
        scene_toggle(g_api_shell, o, n);
    }

    return 0;
}

static int api_set_fraction(lua_State *L) {
    const char *out = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    float f = (float)lua_tonumber(L, 3);
    struct output *o = NULL;
    struct node *n = out && nn ? api_find_node(out, nn, &o) : NULL;

    if (n && o) {
        scene_set_fraction(g_api_shell, o, n, f);
    }

    return 0;
}

static int api_set_image(lua_State *L) {
    const char *out = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    const char *path = lua_tostring(L, 3);
    struct output *o = NULL;
    struct node *n = out && nn ? api_find_node(out, nn, &o) : NULL;

    if (n && o) {
        scene_set_image(g_api_shell, o, n, path);
    }

    return 0;
}

static struct output *api_find_output(const char *out_name) {
    if (!out_name || !g_api_shell) {
        return NULL;
    }

    for (int i = 0; i < g_api_shell->output_count; i++) {
        if (strcmp(g_api_shell->outputs[i].name, out_name) == 0) {
            return &g_api_shell->outputs[i];
        }
    }

    return NULL;
}

static int node_find_index(struct output *o, const char *name) {
    if (!o || !name) {
        return -1;
    }

    for (int i = 0; i < o->node_count; i++) {
        if (strcmp(o->nodes[i].name, name) == 0) {
            return i;
        }
    }

    return -1;
}

static void node_runtime_clear(struct shell *shell, struct node *n) {
    if (n->tex >= 0) {
        texture_release(shell, n->tex);
        n->tex = -1;
    }

    free(n->cmd);
    n->cmd = NULL;

    lua_State *L = shell->lua;
    if (!L) {
        return;
    }

    if (n->click_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->click_ref);
        n->click_ref = LUA_NOREF;
    }
    if (n->scroll_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->scroll_ref);
        n->scroll_ref = LUA_NOREF;
    }
    if (n->style_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->style_ref);
        n->style_ref = LUA_NOREF;
    }
    if (n->data_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->data_ref);
        n->data_ref = LUA_NOREF;
    }
    if (n->hover_ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, n->hover_ref);
        n->hover_ref = LUA_NOREF;
    }
}

static void node_remove_at(struct shell *shell, struct output *o, int idx) {
    node_runtime_clear(shell, &o->nodes[idx]);

    int after = o->node_count - idx - 1;
    if (after > 0) {
        memmove(&o->nodes[idx], &o->nodes[idx + 1], (size_t)after * sizeof(*o->nodes));
    }
    o->node_count--;

    for (int i = 0; i < o->node_count; i++) {
        if (o->nodes[i].parent > idx) {
            o->nodes[i].parent--;
        }
        if (o->nodes[i].anchor > idx) {
            o->nodes[i].anchor--;
        }
    }

    int oidx = (int)(o - shell->outputs);
    for (int i = 0; i < MAX_SOURCES; i++) {
        struct source *s = &shell->sources[i];
        if (s->used && s->output_idx == oidx && s->node_idx > idx) {
            s->node_idx--;
        }
    }
}

static void node_update_exclusive_zone(struct shell *shell, struct output *o) {
    struct scene_spec *spec = NULL;
    struct scene_spec *fallback = NULL;

    for (int i = 0; i < shell->spec_count; i++) {
        if (strcmp(shell->specs[i].key, o->name) == 0) {
            spec = &shell->specs[i];
            break;
        }
        if (strcmp(shell->specs[i].key, "*") == 0) {
            fallback = &shell->specs[i];
        }
    }

    if (!spec) {
        spec = fallback;
    }
    if (!spec) {
        return;
    }

    o->exclusive_zone = spec->exclusive_zone;

    if (o->exclusive_zone == -2) {
        int64_t max_y = 0;
        for (int i = 0; i < o->node_count; i++) {
            struct node *n = &o->nodes[i];
            if (n->parent != -1 || !n->reserve || n->popup) {
                continue;
            }
            int64_t bottom = (int64_t)n->ry + (int64_t)n->rh;
            if (bottom > max_y) {
                max_y = bottom;
            }
        }
        o->exclusive_zone = clamp_i32(max_y);
    }

    wl_update_exclusive_zone(o);
}

/* scene_layout_base positions popups at their vx/vy origin; keep the rects
   (including in-flight popup animations) so children never lay out against
   a popup that is momentarily at (0,0). */
static void layout_base_keep_popups(struct output *o) {
    int32_t sx[MAX_NODES];
    int32_t sy[MAX_NODES];
    int32_t sw[MAX_NODES];
    int32_t sh[MAX_NODES];

    for (int i = 0; i < o->node_count; i++) {
        struct node *n = &o->nodes[i];
        if (n->popup) {
            sx[i] = n->rx;
            sy[i] = n->ry;
            sw[i] = n->rw;
            sh[i] = n->rh;
        }
    }

    scene_layout_base(g_api_shell, o);

    for (int i = 0; i < o->node_count; i++) {
        struct node *n = &o->nodes[i];
        if (n->popup) {
            /* The rect just computed from vw/vh is the open geometry.
               Keep it before restoring the animated rect, otherwise
               resize requests never reach the animation target. */
            n->open_w = n->rw;
            n->open_h = n->rh;

            n->rx = sx[i];
            n->ry = sy[i];
            n->rw = sw[i];
            n->rh = sh[i];
        }
    }
}

static void node_mutation_finish(struct shell *shell, struct output *o) {
    shell->hover_node = NULL;
    shell->hover_output = NULL;
    shell->press_node = NULL;
    shell->press_output = NULL;
    shell->tooltip.active = 0;
    shell->tooltip.visible = 0;
    shell->tooltip.output = NULL;

    /* Popups are positioned at the end of a layout pass, so children laid out
       in that same pass still use the popup's pre-position rect. A second
       pass settles children onto the final popup geometry (avoids a visible
       one-frame jump). */
    scene_layout(shell, o);
    scene_layout(shell, o);
    sources_sync_output(shell, o);

    o->dirty = true;
    o->reserve_dirty = true;
    o->region_dirty = true;
    o->reserve_region_dirty = true;
}

static int api_add_node(lua_State *L) {
    const char *out_name = lua_tostring(L, 1);
    struct output *o = out_name ? api_find_output(out_name) : NULL;

    if (!o || !lua_istable(L, 2) || o->node_count >= MAX_NODES) {
        lua_pushboolean(L, 0);
        return 1;
    }

    /* parse_node resolves a parent by name against earlier specs. Present the
       live nodes as a name-only spec so names map to the same indices. */
    struct node_spec *tmp = calloc((size_t)(o->node_count > 0 ? o->node_count : 1), sizeof(*tmp));
    if (!tmp) {
        lua_pushboolean(L, 0);
        return 1;
    }

    for (int i = 0; i < o->node_count; i++) {
        copy_str(tmp[i].name, o->nodes[i].name, NAME_LEN);
    }

    struct scene_spec names;
    memset(&names, 0, sizeof(names));
    names.nodes = tmp;
    names.count = o->node_count;

    struct node_spec sn;
    int rc = parse_node(L, 2, &names, &sn);
    free(tmp);

    if (rc != 0) {
        lua_pushboolean(L, 0);
        return 1;
    }

    if (o->node_count == o->node_capacity) {
        int cap = o->node_capacity > 0 ? o->node_capacity * 2 : 8;
        if (cap > MAX_NODES) {
            cap = MAX_NODES;
        }
        struct node *p = realloc(o->nodes, (size_t)cap * sizeof(*p));
        if (!p) {
            node_spec_clear(L, &sn);
            lua_pushboolean(L, 0);
            return 1;
        }
        memset(p + o->node_capacity, 0, (size_t)(cap - o->node_capacity) * sizeof(*p));
        o->nodes = p;
        o->node_capacity = cap;
    }

    int idx = o->node_count;
    struct node *n = &o->nodes[idx];
    memset(n, 0, sizeof(*n));

    copy_str(n->name, sn.name, NAME_LEN);
    n->parent = sn.parent;
    n->vx = sn.x;
    n->vy = sn.y;
    n->vw = sn.w;
    n->vh = sn.h;
    n->base_styles[0] = sn.styles[0];
    n->base_styles[1] = sn.styles[1];
    n->base_styles[2] = sn.styles[2];
    n->styles[0] = sn.styles[0];
    n->styles[1] = sn.styles[1];
    n->styles[2] = sn.styles[2];
    n->shape = sn.shape;
    n->interactive = sn.interactive;
    n->click_ref = sn.click_ref;
    n->scroll_ref = sn.scroll_ref;
    n->style_ref = sn.style_ref;
    n->data_ref = sn.data_ref;
    n->hover_ref = sn.hover_ref;
    n->tex = -1;
    copy_str(n->image, sn.image, IMAGE_LEN);
    copy_str(n->tooltip, sn.tooltip, TEXT_LEN);
    n->state = STATE_BASE;
    copy_str(n->text, sn.text, TEXT_LEN);
    copy_str(n->font, sn.font, FONT_LEN);
    n->font_size = sn.font_size;
    n->align_h = sn.align_h;
    n->align_v = sn.align_v;
    n->cmd = dup_str(sn.cmd);
    n->interval = sn.interval;
    n->is_stream = sn.is_stream;
    n->pack = sn.pack;
    n->gap = sn.gap;
    n->min_w = sn.min_w;
    n->min_h = sn.min_h;
    n->reserve = sn.reserve;
    n->w_auto = sn.w.is_auto;
    n->h_auto = sn.h.is_auto;
    n->ox = sn.x.off;
    n->open = sn.open;
    n->popup = sn.popup;
    n->drawer = sn.drawer;
    n->side = sn.side;
    n->offset = sn.offset;
    n->closed_offset = sn.closed_offset;
    n->margin = sn.margin;
    n->closed_w = sn.closed_w;
    n->closed_h = sn.closed_h;
    n->style_duration = sn.anim_ms;
    n->geom_duration = sn.geom_anim_ms;
    n->style_easing = sn.style_easing;
    n->geom_easing = sn.geom_easing;
    n->fraction = sn.fraction;
    n->fraction_auto = sn.fraction_auto;
    n->radius_top = sn.radius_top;
    n->radius_bottom = sn.radius_bottom;
    n->no_top_border = sn.no_top_border;
    n->anchor = -1;
    copy_str(n->anchor_name, sn.anchor, NAME_LEN);
    n->measure_dirty = 1;
    n->visible = 1;
    n->eff_alpha = 1.0f;

    o->node_count++;

    /* Ownership of cmd and registry refs now belongs to the node. */
    if (n->parent >= 0 && n->parent < idx) {
        n->reserve = o->nodes[n->parent].reserve;
    }
    if (n->anchor_name[0]) {
        n->anchor = node_find_index(o, n->anchor_name);
    }
    if (n->shape == SHAPE_IMAGE) {
        n->tex = texture_acquire(g_api_shell, n->image);
    }

    layout_base_keep_popups(o);

    if (n->popup) {
        float t[ANIM_FLOATS];
        popup_target(o, n, n->open, t);
        set_static_geom_float(n, t);
        apply_geom_values(n);

        layout_base_keep_popups(o);
    } else {
        scene_setup_anim_node(o, n);

        /* Slide/fade the new node in from slightly below its final spot. */
        float from[ANIM_FLOATS];
        float to[ANIM_FLOATS];

        memset(from, 0, sizeof(from));
        memset(to, 0, sizeof(to));

        to[ANIM_X] = (float)n->rx;
        to[ANIM_Y] = (float)n->ry;
        to[ANIM_W] = (float)n->rw;
        to[ANIM_H] = (float)n->rh;
        to[ANIM_OPACITY] = 1.0f;

        memcpy(from, to, sizeof(from));
        from[ANIM_Y] = to[ANIM_Y] + 8.0f;
        from[ANIM_OPACITY] = 0.0f;

        memcpy(n->geom_anim.cur, from, sizeof(from));
        memcpy(n->geom_anim.from, from, sizeof(from));
        memcpy(n->geom_anim.to, to, sizeof(to));
        n->geom_anim.mask = ANIM_MASK_GEOM;
        n->geom_anim.duration = 180;
        n->geom_anim.easing = EASE_SMOOTH;
        n->geom_anim.start = now_ms();
        n->geom_anim.active = 1;
        apply_geom_values(n);
    }

    node_update_exclusive_zone(g_api_shell, o);
    node_mutation_finish(g_api_shell, o);

    lua_pushboolean(L, 1);
    return 1;
}

static int api_remove_node(lua_State *L) {
    const char *out_name = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    struct output *o = out_name ? api_find_output(out_name) : NULL;
    int idx = o ? node_find_index(o, nn) : -1;

    if (idx < 0) {
        lua_pushboolean(L, 0);
        return 1;
    }

    node_remove_at(g_api_shell, o, idx);
    node_update_exclusive_zone(g_api_shell, o);
    node_mutation_finish(g_api_shell, o);

    lua_pushboolean(L, 1);
    return 1;
}

static int api_clear_nodes(lua_State *L) {
    const char *out_name = lua_tostring(L, 1);
    const char *prefix = lua_tostring(L, 2);
    struct output *o = out_name ? api_find_output(out_name) : NULL;
    int removed = 0;

    if (!o || !prefix || !prefix[0]) {
        lua_pushinteger(L, 0);
        return 1;
    }

    size_t plen = strlen(prefix);

    int first = -1;
    for (int i = 0; i < o->node_count; i++) {
        if (strncmp(o->nodes[i].name, prefix, plen) == 0) {
            first = i;
            break;
        }
    }

    if (first >= 0) {
        int suffix = 1;
        for (int i = first; i < o->node_count; i++) {
            if (strncmp(o->nodes[i].name, prefix, plen) != 0) {
                suffix = 0;
                break;
            }
        }

        if (suffix) {
            removed = o->node_count - first;
            for (int i = first; i < o->node_count; i++) {
                node_runtime_clear(g_api_shell, &o->nodes[i]);
            }
            o->node_count = first;
        } else {
            for (int i = o->node_count - 1; i >= 0; i--) {
                if (strncmp(o->nodes[i].name, prefix, plen) == 0) {
                    node_remove_at(g_api_shell, o, i);
                    removed++;
                }
            }
        }

        node_update_exclusive_zone(g_api_shell, o);
        node_mutation_finish(g_api_shell, o);
    }

    lua_pushinteger(L, removed);
    return 1;
}

static int api_set_size(lua_State *L) {
    const char *out_name = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    struct output *o = NULL;
    struct node *n = out_name && nn ? api_find_node(out_name, nn, &o) : NULL;

    if (!n || !o) {
        lua_pushboolean(L, 0);
        return 1;
    }

    if (lua_isnumber(L, 3) || lua_isstring(L, 3)) {
        parse_val(L, 3, &n->vw);
    }
    if (lua_isnumber(L, 4) || lua_isstring(L, 4)) {
        parse_val(L, 4, &n->vh);
    }

    n->measure_dirty = 1;
    layout_base_keep_popups(o);

    if (n->popup) {
        /* Never re-init a popup's animation from the base layout: that would
           snap the popup rect to its vx/vy origin (0,0) while its children
           have already been laid out relative to that origin. Update the
           popup target instead, keeping an in-flight animation intact. */
        float t[ANIM_FLOATS];
        popup_target(o, n, n->open, t);

        if (n->geom_anim.active) {
            memcpy(n->geom_anim.to, t, sizeof(t));
        } else {
            set_static_geom_float(n, t);
            apply_geom_values(n);
        }

        layout_base_keep_popups(o);
    } else {
        scene_setup_anim_node(o, n);
    }

    node_mutation_finish(g_api_shell, o);

    lua_pushboolean(L, 1);
    return 1;
}

static void val_set_int(struct val *v, int32_t i) {
    v->is_auto = false;
    v->pct = false;
    v->f = 0.0;
    v->off = 0;
    v->i = i;
}

/* Size a popup to the measured text of its children plus padding. */
static int api_fit_node(lua_State *L) {
    const char *out_name = lua_tostring(L, 1);
    const char *nn = lua_tostring(L, 2);
    int32_t pad_x = (int32_t)luaL_optinteger(L, 3, 24);
    int32_t pad_y = (int32_t)luaL_optinteger(L, 4, 12);
    int32_t min_w = (int32_t)luaL_optinteger(L, 5, 0);
    int32_t min_h = (int32_t)luaL_optinteger(L, 6, 0);
    struct output *o = NULL;
    struct node *n = out_name && nn ? api_find_node(out_name, nn, &o) : NULL;

    if (!n || !o || !n->popup) {
        lua_pushboolean(L, 0);
        return 1;
    }

    int idx = (int)(n - o->nodes);
    int32_t max_x = 0;
    int32_t max_y = 0;

    for (int i = 0; i < o->node_count; i++) {
        struct node *c = &o->nodes[i];

        if (c->parent != idx || c->shape != SHAPE_TEXT || c->popup) {
            continue;
        }

        /* Children are laid out against the popup's pre-position origin and
           the popup itself gets moved at the end of the pass, so their
           absolute rects are not comparable. Use the configured offset for
           absolutely positioned children; packed ones need the rect delta. */
        int32_t off_x;
        int32_t off_y;

        if (c->pack != PACK_NONE) {
            off_x = c->rx - n->rx;
            off_y = c->ry - n->ry;
        } else {
            off_x = eval_val(&c->vx, n->rw);
            off_y = eval_val(&c->vy, n->rh);
        }

        /* Text extent, not node rect: rows usually stretch to the popup
           width ("100%-28"), so their rect says nothing about the text. */
        int32_t cw = c->shape == SHAPE_TEXT ? (c->tw > c->min_w ? c->tw : c->min_w) : c->rw;
        int32_t ch = c->h_auto ? c->th : c->rh;

        int32_t x2 = off_x + cw;
        int32_t y2 = off_y + ch;

        if (x2 > max_x) {
            max_x = x2;
        }
        if (y2 > max_y) {
            max_y = y2;
        }
    }

    if (max_x <= 0 || max_y <= 0) {
        lua_pushboolean(L, 0);
        return 1;
    }

    int32_t fw = max_x + pad_x;
    int32_t fh = max_y + pad_y;

    if (fw < min_w) {
        fw = min_w;
    }
    if (fh < min_h) {
        fh = min_h;
    }

    val_set_int(&n->vw, fw);
    val_set_int(&n->vh, fh);

    n->measure_dirty = 1;

    layout_base_keep_popups(o);

    float t[ANIM_FLOATS];
    popup_target(o, n, n->open, t);

    if (n->geom_anim.active) {
        memcpy(n->geom_anim.to, t, sizeof(t));
    } else {
        set_static_geom_float(n, t);
        apply_geom_values(n);
    }

    layout_base_keep_popups(o);
    node_mutation_finish(g_api_shell, o);

    lua_pushboolean(L, 1);
    return 1;
}

int scene_load(struct shell *shell) {
    lua_State *L = luaL_newstate();
    if (!L) {
        return -1;
    }

    luaL_openlibs(L);

    g_api_shell = shell;
    lua_newtable(L);
    lua_pushcfunction(L, api_set_text);
    lua_setfield(L, -2, "set_text");
    lua_pushcfunction(L, api_set_stream);
    lua_setfield(L, -2, "set_stream");
    lua_pushcfunction(L, api_exec);
    lua_setfield(L, -2, "exec");
    lua_pushcfunction(L, api_set_open);
    lua_setfield(L, -2, "set_open");
    lua_pushcfunction(L, api_toggle);
    lua_setfield(L, -2, "toggle");
    lua_pushcfunction(L, api_set_fraction);
    lua_setfield(L, -2, "set_fraction");
    lua_pushcfunction(L, api_set_image);
    lua_setfield(L, -2, "set_image");
    lua_pushcfunction(L, api_add_node);
    lua_setfield(L, -2, "add_node");
    lua_pushcfunction(L, api_remove_node);
    lua_setfield(L, -2, "remove_node");
    lua_pushcfunction(L, api_clear_nodes);
    lua_setfield(L, -2, "clear_nodes");
    lua_pushcfunction(L, api_set_size);
    lua_setfield(L, -2, "set_size");
    lua_pushcfunction(L, api_fit_node);
    lua_setfield(L, -2, "fit_node");
    lua_setglobal(L, "vult");

    if (luaL_loadfile(L, shell->config_path) != LUA_OK || lua_pcall(L, 0, 1, 0) != LUA_OK) {
        fprintf(stderr, "vult-overlay: %s\n", lua_tostring(L, -1));
        lua_close(L);
        return -1;
    }

    if (!lua_istable(L, -1)) {
        fprintf(stderr, "vult-overlay: config must return a table\n");
        lua_close(L);
        return -1;
    }

    struct tooltip_spec tooltip = shell->tooltip_def;
    tooltip_defaults(&tooltip);
    lua_getfield(L, -1, "tooltip");
    if (lua_istable(L, -1)) {
        parse_tooltip_spec(L, -1, &tooltip);
    }
    lua_pop(L, 1);

    struct scene_spec *specs = NULL;
    int count = 0;
    int capacity = 0;

    if (parse_outputs(L, &specs, &count, &capacity) < 0) {
        spec_set_free(L, specs, count);
        lua_close(L);
        return -1;
    }

    lua_pop(L, 1);

    shell->hover_node = NULL;
    shell->hover_output = NULL;
    shell->press_node = NULL;
    shell->press_output = NULL;
    shell->tooltip.active = 0;
    shell->tooltip.visible = 0;
    shell->tooltip.output = NULL;

    spec_set_free(shell->lua, shell->specs, shell->spec_count);
    if (shell->lua) {
        lua_close(shell->lua);
    }

    shell->specs = specs;
    shell->spec_count = count;
    shell->spec_capacity = capacity;
    shell->tooltip_def = tooltip;
    shell->lua = L;

    texture_clear(shell);

    for (int i = 0; i < shell->output_count; i++) {
        struct output *o = &shell->outputs[i];
        if (o->configured) {
            scene_instantiate(shell, o, 0);
            wl_update_exclusive_zone(o);
            o->region_dirty = true;
            if (o->reserve_configured) {
                o->reserve_region_dirty = true;
                o->reserve_dirty = true;
            }
        }
    }

    return 0;
}

void style_to_floats(const struct style *st, float *out);

struct saved_node {
    char name[NAME_LEN];
    char text[TEXT_LEN];
    char image[IMAGE_LEN];
    char *cmd;
    float fraction;
    int open;
    int is_stream;
    int32_t interval;
};

static struct saved_node *save_runtime(struct output *output, int *count) {
    *count = output->node_count;
    if (*count <= 0) {
        return NULL;
    }

    struct saved_node *saved = calloc((size_t)*count, sizeof(*saved));
    if (!saved) {
        *count = 0;
        return NULL;
    }

    for (int i = 0; i < *count; i++) {
        struct node *n = &output->nodes[i];
        copy_str(saved[i].name, n->name, NAME_LEN);
        copy_str(saved[i].text, n->text, TEXT_LEN);
        copy_str(saved[i].image, n->image, IMAGE_LEN);
        saved[i].cmd = dup_str(n->cmd);
        saved[i].fraction = n->fraction;
        saved[i].open = n->open;
        saved[i].is_stream = n->is_stream;
        saved[i].interval = n->interval;
    }

    return saved;
}

static void restore_runtime(struct shell *shell, struct output *output,
                            const struct saved_node *saved, int count) {
    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        for (int k = 0; k < count; k++) {
            const struct saved_node *s = &saved[k];
            if (strcmp(s->name, n->name) != 0) {
                continue;
            }

            copy_str(n->text, s->text, TEXT_LEN);
            n->measure_dirty = 1;
            free(n->cmd);
            n->cmd = dup_str(s->cmd);
            n->is_stream = s->is_stream;
            n->interval = s->interval;
            n->open = s->open;
            n->fraction = s->fraction;
            n->visible = s->open || (n->popup == 0 && n->drawer == DRAWER_NONE);

            if (s->image[0] && strcmp(s->image, n->image) != 0) {
                if (n->tex >= 0) {
                    texture_release(shell, n->tex);
                }
                copy_str(n->image, s->image, IMAGE_LEN);
                n->tex = texture_acquire(shell, n->image);
            }
            break;
        }
    }
}

static void free_saved(struct saved_node *saved, int count) {
    if (!saved) {
        return;
    }
    for (int i = 0; i < count; i++) {
        free(saved[i].cmd);
    }
    free(saved);
}

void scene_instantiate(struct shell *shell, struct output *output, int preserve) {
    int saved_count = 0;
    struct saved_node *saved = preserve ? save_runtime(output, &saved_count) : NULL;

    for (int i = 0; i < output->node_count; i++) {
        if (output->nodes[i].tex >= 0) {
            texture_release(shell, output->nodes[i].tex);
        }
        free(output->nodes[i].cmd);
    }
    free(output->nodes);
    output->nodes = NULL;
    output->node_count = 0;
    output->node_capacity = 0;

    struct scene_spec *spec = NULL;
    struct scene_spec *fallback = NULL;

    for (int i = 0; i < shell->spec_count; i++) {
        if (strcmp(shell->specs[i].key, output->name) == 0) {
            spec = &shell->specs[i];
            break;
        }
        if (strcmp(shell->specs[i].key, "*") == 0) {
            fallback = &shell->specs[i];
        }
    }

    if (!spec) {
        spec = fallback;
    }

    shell->hover_node = NULL;
    shell->hover_output = NULL;
    shell->press_node = NULL;
    shell->press_output = NULL;
    shell->tooltip.active = 0;
    shell->tooltip.visible = 0;
    shell->tooltip.output = NULL;

    if (!spec) {
        free_saved(saved, saved_count);
        output->dirty = true;
        return;
    }

    output->nodes = calloc((size_t)spec->count, sizeof(*output->nodes));
    if (!output->nodes && spec->count > 0) {
        free_saved(saved, saved_count);
        output->dirty = true;
        return;
    }
    output->node_capacity = spec->count;

    for (int i = 0; i < spec->count; i++) {
        struct node_spec *sn = &spec->nodes[i];
        struct node *n = &output->nodes[i];

        memset(n, 0, sizeof(*n));

        copy_str(n->name, sn->name, NAME_LEN);
        n->parent = sn->parent;
        n->vx = sn->x;
        n->vy = sn->y;
        n->vw = sn->w;
        n->vh = sn->h;
        n->base_styles[0] = sn->styles[0];
        n->base_styles[1] = sn->styles[1];
        n->base_styles[2] = sn->styles[2];
        n->styles[0] = sn->styles[0];
        n->styles[1] = sn->styles[1];
        n->styles[2] = sn->styles[2];
        n->shape = sn->shape;
        n->interactive = sn->interactive;
        n->click_ref = sn->click_ref;
        n->scroll_ref = sn->scroll_ref;
        n->style_ref = sn->style_ref;
        n->data_ref = sn->data_ref;
        n->hover_ref = sn->hover_ref;
        n->tex = -1;
        copy_str(n->image, sn->image, IMAGE_LEN);
        copy_str(n->tooltip, sn->tooltip, TEXT_LEN);
        n->state = STATE_BASE;
        copy_str(n->text, sn->text, TEXT_LEN);
        copy_str(n->font, sn->font, FONT_LEN);
        n->font_size = sn->font_size;
        n->align_h = sn->align_h;
        n->align_v = sn->align_v;
        n->cmd = dup_str(sn->cmd);
        n->interval = sn->interval;
        n->is_stream = sn->is_stream;
        n->pack = sn->pack;
        n->gap = sn->gap;
        n->min_w = sn->min_w;
        n->min_h = sn->min_h;
        n->reserve = sn->reserve;
        n->w_auto = sn->w.is_auto;
        n->h_auto = sn->h.is_auto;
        n->ox = sn->x.off;
        n->open = sn->open;
        n->popup = sn->popup;
        n->drawer = sn->drawer;
        n->side = sn->side;
        n->offset = sn->offset;
        n->closed_offset = sn->closed_offset;
        n->margin = sn->margin;
        n->closed_w = sn->closed_w;
        n->closed_h = sn->closed_h;
        n->style_duration = sn->anim_ms;
        n->geom_duration = sn->geom_anim_ms;
        n->style_easing = sn->style_easing;
        n->geom_easing = sn->geom_easing;
        n->fraction = sn->fraction;
        n->fraction_auto = sn->fraction_auto;
        n->radius_top = sn->radius_top;
        n->radius_bottom = sn->radius_bottom;
        n->no_top_border = sn->no_top_border;
        n->anchor = -1;
        copy_str(n->anchor_name, sn->anchor, NAME_LEN);
        n->measure_dirty = 1;
        n->visible = 1;
        n->eff_alpha = 1.0f;

        if (sn->parent >= 0 && sn->parent < i) {
            n->reserve = output->nodes[sn->parent].reserve;
        }

        if (sn->shape == SHAPE_IMAGE) {
            n->tex = texture_acquire(shell, sn->image);
        }

        output->node_count++;
    }

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];
        if (!n->anchor_name[0]) {
            continue;
        }

        n->anchor = -1;
        for (int k = 0; k < output->node_count; k++) {
            if (strcmp(output->nodes[k].name, n->anchor_name) == 0) {
                n->anchor = k;
                break;
            }
        }
    }

    if (saved) {
        restore_runtime(shell, output, saved, saved_count);
        free_saved(saved, saved_count);
    }

    scene_layout_base(shell, output);
    scene_setup_anim(output);
    scene_layout_full(shell, output);

    output->exclusive_zone = spec->exclusive_zone;
    if (output->exclusive_zone == -2) {
        int64_t max_y = 0;
        for (int i = 0; i < output->node_count; i++) {
            struct node *n = &output->nodes[i];
            if (n->parent != -1 || !n->reserve || n->popup) {
                continue;
            }
            int64_t bottom = (int64_t)n->ry + (int64_t)n->rh;
            if (bottom > max_y) {
                max_y = bottom;
            }
        }
        output->exclusive_zone = clamp_i32(max_y);
    }

    sources_sync_output(shell, output);
    if (shell->debug) {
        for (int i = 0; i < output->node_count; i++) {
            struct node *n = &output->nodes[i];
            if (strcmp(n->name, "bar") == 0 || strcmp(n->name, "music_popup") == 0) {
                fprintf(stderr, "rect %s reserve=%d x=%d y=%d w=%d h=%d bottom=%d\n",
                        n->name, n->reserve, n->rx, n->ry, n->rw, n->rh, n->ry + n->rh);
            }
        }
    }
    output->dirty = true;
    output->reserve_dirty = true;
    output->region_dirty = true;
    output->reserve_region_dirty = true;
}

void scene_layout(struct shell *shell, struct output *output) {
    scene_layout_full(shell, output);
}

void scene_scale_changed(struct shell *shell, struct output *output) {
    /* Text is measured in physical pixels, so a scale change invalidates every
       cached measurement. Mark all text nodes dirty before re-laying out. */
    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];
        if (n->shape == SHAPE_TEXT) {
            n->measure_dirty = 1;
        }
    }

    scene_layout_full(shell, output);
    output->dirty = true;
    output->region_dirty = true;
}

struct node *scene_hit(struct output *output, int32_t x, int32_t y, int reserve_only) {
    for (int i = output->node_count - 1; i >= 0; i--) {
        struct node *n = &output->nodes[i];

        if (!n->interactive) {
            continue;
        }

        if (n->reserve != reserve_only) {
            continue;
        }

        if (!scene_node_visible(output, n)) {
            continue;
        }

        if (x >= n->rx && x < n->rx + n->rw && y >= n->ry && y < n->ry + n->rh) {
            return n;
        }
    }

    return NULL;
}

void scene_click(struct shell *shell, struct output *output, struct node *node,
                 uint32_t button, int32_t x, int32_t y) {
    (void)shell;
    (void)output;
    (void)node;
    (void)button;
    (void)x;
    (void)y;

    if (!shell->lua || node->click_ref == LUA_NOREF) {
        return;
    }

    lua_rawgeti(shell->lua, LUA_REGISTRYINDEX, node->click_ref);
    lua_pushstring(shell->lua, output->name);
    lua_pushstring(shell->lua, node->name);
    lua_pushinteger(shell->lua, (lua_Integer)button);
    lua_pushinteger(shell->lua, x);
    lua_pushinteger(shell->lua, y);

    if (lua_pcall(shell->lua, 5, 0, 0) != LUA_OK) {
        fprintf(stderr, "vult-overlay: %s\n", lua_tostring(shell->lua, -1));
        lua_pop(shell->lua, 1);
    }
}

void scene_cleanup(struct shell *shell) {
    spec_set_free(shell->lua, shell->specs, shell->spec_count);
    shell->specs = NULL;
    shell->spec_count = 0;
    shell->spec_capacity = 0;

    for (int i = 0; i < shell->output_count; i++) {
        struct output *o = &shell->outputs[i];
        for (int k = 0; k < o->node_count; k++) {
            free(o->nodes[k].cmd);
        }
        free(o->nodes);
        o->nodes = NULL;
        o->node_count = 0;
        o->node_capacity = 0;
    }

    if (shell->lua) {
        lua_close(shell->lua);
        shell->lua = NULL;
    }
    if (shell->inotify_fd >= 0) {
        close(shell->inotify_fd);
        shell->inotify_fd = -1;
    }
}

int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

void style_to_floats(const struct style *st, float *out) {
    float a = (st->color & 0xff) / 255.0f;
    out[0] = srgb_to_linear(((st->color >> 24) & 0xff) / 255.0f);
    out[1] = srgb_to_linear(((st->color >> 16) & 0xff) / 255.0f);
    out[2] = srgb_to_linear(((st->color >> 8) & 0xff) / 255.0f);
    out[3] = a;
    float ba = (st->border_color & 0xff) / 255.0f;
    out[4] = srgb_to_linear(((st->border_color >> 24) & 0xff) / 255.0f);
    out[5] = srgb_to_linear(((st->border_color >> 16) & 0xff) / 255.0f);
    out[6] = srgb_to_linear(((st->border_color >> 8) & 0xff) / 255.0f);
    out[7] = ba;
    out[8] = (float)st->radius;
    out[9] = (float)st->border;
}

void scene_set_state(struct shell *shell, struct output *output, struct node *node, int state) {
    if (node->state == state) {
        return;
    }

    node->state = (uint8_t)state;
    scene_refresh_styles(shell, output, node);
    scene_sync_style_anim(shell, output, node, now_ms());
}

void scene_text_changed(struct shell *shell, struct output *output, struct node *node) {
    node->measure_dirty = 1;
    scene_measure(shell, output);

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];
        if (n->w_auto) {
            n->open_w = n->tw > n->min_w ? n->tw : n->min_w;
        }
        if (n->h_auto) {
            n->open_h = n->th > n->min_h ? n->th : n->min_h;
        }
    }

    if (node->fraction_auto) {
        float nf = parse_fraction_text(node->text);
        if (nf >= 0.0f && fabsf(nf - node->fraction) > 0.0001f) {
            node->fraction = nf;
            float t[ANIM_FLOATS];
            memset(t, 0, sizeof(t));
            t[ANIM_FRACTION] = nf;
            node->frac_anim.duration = node->geom_duration;
            node->frac_anim.easing = node->geom_easing;
            anim_begin(&node->frac_anim, t, ANIM_MASK_FRACTION, now_ms());
        }
    }

    scene_refresh_styles(shell, output, node);
    scene_sync_style_anim(shell, output, node, now_ms());
    scene_layout_full(shell, output);
    scene_mark_dirty(output, node);
}

void scene_set_fraction(struct shell *shell, struct output *output, struct node *node, float fraction) {
    float f = clampf(fraction, 0.0f, 1.0f);

    if (fabsf(f - node->fraction) <= 0.0001f) {
        return;
    }

    node->fraction = f;

    float t[ANIM_FLOATS];
    memset(t, 0, sizeof(t));
    t[ANIM_FRACTION] = f;

    node->frac_anim.duration = node->geom_duration;
    node->frac_anim.easing = node->geom_easing;
    anim_begin(&node->frac_anim, t, ANIM_MASK_FRACTION, now_ms());

    scene_refresh_styles(shell, output, node);
    scene_sync_style_anim(shell, output, node, now_ms());
    scene_mark_dirty(output, node);
}

void scene_set_image(struct shell *shell, struct output *output, struct node *node, const char *path) {
    if (!node || node->shape != SHAPE_IMAGE) {
        return;
    }

    if (!path || !path[0]) {
        if (node->tex >= 0) {
            texture_release(shell, node->tex);
            node->tex = -1;
        }
        node->image[0] = '\0';
        scene_mark_dirty(output, node);
        return;
    }

    if (node->image[0] && strcmp(node->image, path) == 0) {
        return;
    }

   	int nt = texture_acquire(shell, path);
	if (nt < 0) {
		return;
	}
	int old = node->tex;
	node->tex = nt;
	copy_str(node->image, path, IMAGE_LEN);
	if (old >= 0 && old != nt) {
		texture_release(shell, old);
	}

    node->fade_anim.cur[ANIM_FADE] = 0.0f;
    node->fade_anim.from[ANIM_FADE] = 0.0f;

    float t[ANIM_FLOATS];
    memset(t, 0, sizeof(t));
    t[ANIM_FADE] = 1.0f;

    node->fade_anim.duration = node->geom_duration;
    node->fade_anim.easing = EASE_SMOOTH;
    anim_begin(&node->fade_anim, t, ANIM_MASK_FADE, now_ms());

    scene_mark_dirty(output, node);
}

void scene_data(struct shell *shell, struct output *output, struct node *node, const char *line) {
    if (!shell->lua || node->data_ref == LUA_NOREF || !line) {
        return;
    }

    lua_rawgeti(shell->lua, LUA_REGISTRYINDEX, node->data_ref);
    lua_pushstring(shell->lua, output->name);
    lua_pushstring(shell->lua, node->name);
    lua_pushstring(shell->lua, line);

    if (lua_pcall(shell->lua, 3, 0, 0) != LUA_OK) {
        fprintf(stderr, "vult-overlay: on_data: %s\n", lua_tostring(shell->lua, -1));
        lua_pop(shell->lua, 1);
    }
}

void scene_hover(struct shell *shell, struct output *output, struct node *node, int entered) {
    if (!shell->lua || !node || node->hover_ref == LUA_NOREF) {
        return;
    }

    lua_rawgeti(shell->lua, LUA_REGISTRYINDEX, node->hover_ref);
    lua_pushstring(shell->lua, output->name);
    lua_pushstring(shell->lua, node->name);
    lua_pushboolean(shell->lua, entered);

    if (lua_pcall(shell->lua, 3, 0, 0) != LUA_OK) {
        fprintf(stderr, "vult-overlay: on_hover: %s\n", lua_tostring(shell->lua, -1));
        lua_pop(shell->lua, 1);
    }
}

void scene_set_open(struct shell *shell, struct output *output, struct node *node, int open) {
    (void)shell;

    open = open ? 1 : 0;

    if (node->open == open && !node->geom_anim.active) {
        return;
    }

    node->open = open;
    node->closing = !open;

    if (open) {
        node->visible = 1;

        /* Freeze the anchor position for this open session. */
        if (node->popup && node->anchor >= 0 && node->anchor < output->node_count) {
            struct node *a = &output->nodes[node->anchor];
            node->anchor_x = a->rx;
            node->anchor_y = a->ry;
            node->anchor_w = a->rw;
            node->anchor_h = a->rh;
            node->anchor_locked = 1;
        }
    }

    float t[ANIM_FLOATS];
    memset(t, 0, sizeof(t));

    uint32_t mask = ANIM_MASK_GEOM;

    if (node->popup) {
        popup_target(output, node, open, t);
    } else if (node->drawer == DRAWER_HORIZONTAL) {
        t[ANIM_X] = (float)node->rx;
        t[ANIM_Y] = (float)node->ry;
        t[ANIM_W] = (float)(open ? node->open_w : node->closed_w);
        t[ANIM_H] = (float)node->open_h;
        t[ANIM_OPACITY] = 1.0f;
        if (node->pack != PACK_NONE) {
            mask &= ~((1u << ANIM_X) | (1u << ANIM_Y));
        }
    } else if (node->drawer == DRAWER_VERTICAL) {
        t[ANIM_X] = (float)node->rx;
        t[ANIM_Y] = (float)node->ry;
        t[ANIM_W] = (float)node->open_w;
        t[ANIM_H] = (float)(open ? node->open_h : node->closed_h);
        t[ANIM_OPACITY] = 1.0f;
        if (node->pack != PACK_NONE) {
            mask &= ~((1u << ANIM_X) | (1u << ANIM_Y));
        }
    } else {
        t[ANIM_X] = (float)node->rx;
        t[ANIM_Y] = (float)node->ry;
        t[ANIM_W] = (float)node->rw;
        t[ANIM_H] = (float)node->rh;
        t[ANIM_OPACITY] = open ? 1.0f : 0.0f;
        mask = (1u << ANIM_OPACITY);
    }

    node->geom_anim.duration = node->geom_duration;
    node->geom_anim.easing = node->geom_easing;
    anim_begin(&node->geom_anim, t, mask, now_ms());

    if (!node->geom_anim.active) {
        apply_geom_values(node);
        if (node->closing) {
            node->visible = 0;
            node->closing = 0;
        }
    }

    scene_layout_full(shell, output);
    scene_mark_dirty(output, node);
}

void scene_toggle(struct shell *shell, struct output *output, struct node *node) {
    scene_set_open(shell, output, node, !node->open);
}

void scene_anim_tick(struct shell *shell, int64_t now) {
    for (int oi = 0; oi < shell->output_count; oi++) {
        struct output *output = &shell->outputs[oi];
        int geom_changed = 0;

        for (int i = 0; i < output->node_count; i++) {
            struct node *n = &output->nodes[i];

            if (n->style_dirty) {
                scene_sync_style_anim(shell, output, n, now);
            }

            if (anim_advance(&n->style_anim, now)) {
                if (n->reserve) {
                    output->reserve_dirty = true;
                } else {
                    output->dirty = true;
                }
            }

            if (anim_advance(&n->geom_anim, now)) {
                apply_geom_values(n);
                geom_changed = 1;

                if (shell->debug && n->popup) {
                    fprintf(stderr, "live %s open=%d x=%d y=%d w=%d h=%d\n",
                            n->name, n->open, n->rx, n->ry, n->rw, n->rh);
                }

                if (n->reserve) {
                    output->reserve_dirty = true;
                    output->reserve_region_dirty = true;
                } else {
                    output->dirty = true;
                    output->region_dirty = true;
                }

                if (!n->geom_anim.active && n->closing) {
                    n->visible = 0;
                    n->closing = 0;
                }
            }

            if (anim_advance(&n->frac_anim, now)) {
                if (n->reserve) {
                    output->reserve_dirty = true;
                } else {
                    output->dirty = true;
                }
            }

            if (anim_advance(&n->fade_anim, now)) {
                if (n->reserve) {
                    output->reserve_dirty = true;
                } else {
                    output->dirty = true;
                }
            }
        }

        if (geom_changed) {
            scene_layout_full(shell, output);
        }
    }

    struct tooltip *tt = &shell->tooltip;

    if (tt->active && tt->output) {
        if (!tt->visible) {
            int64_t show_at = tt->hover_start + shell->tooltip_def.delay;
            if (now >= show_at) {
                struct output *o = tt->output;
                double s = o->fscale > 0.0 ? o->fscale : 1.0;
                int32_t size_px = (int32_t)(shell->tooltip_def.size * s + 0.5);
                size_px = clamp_i32_range(size_px, 1, 4096);

                int32_t asc = 0;
                int32_t desc = 0;
                int32_t wpx = render_measure_text(shell, shell->tooltip_def.font, size_px, tt->text, &asc, &desc);

                tt->width = (int32_t)((double)wpx / s + 0.5) + shell->tooltip_def.padding * 2;
                tt->height = (int32_t)((double)(asc - desc) / s + 0.5) + shell->tooltip_def.padding * 2;
                tt->asc = (int32_t)((double)asc / s + 0.5);

                if (shell->tooltip_def.max_width > 0 && tt->width > shell->tooltip_def.max_width) {
                    tt->width = shell->tooltip_def.max_width;
                }

                tt->x = shell->pointer_x + shell->tooltip_def.offset_x;
                tt->y = shell->pointer_y + shell->tooltip_def.offset_y;

                int32_t sw = o->width > 0 ? o->width : 1;
                int32_t sh = o->height > 0 ? o->height : 1;
                clamp_popup_rect(&tt->x, &tt->y, &tt->width, &tt->height, sw, sh);

                tt->visible = 1;
                o->dirty = true;
            }
        }
    } else if (tt->visible) {
        tt->visible = 0;
        if (tt->output) {
            tt->output->dirty = true;
        }
    }
}

int scene_anim_active(struct shell *shell) {
    for (int i = 0; i < shell->output_count; i++) {
        for (int k = 0; k < shell->outputs[i].node_count; k++) {
            struct node *n = &shell->outputs[i].nodes[k];
            if (n->style_anim.active || n->geom_anim.active || n->frac_anim.active || n->fade_anim.active) {
                return 1;
            }
        }
    }

    return 0;
}

int scene_next_timeout(struct shell *shell, int64_t now) {
    int timeout = -1;

    for (int i = 0; i < shell->output_count; i++) {
        for (int k = 0; k < shell->outputs[i].node_count; k++) {
            struct node *n = &shell->outputs[i].nodes[k];

            if (n->style_anim.active) {
                timeout_min(&timeout, (int64_t)n->style_anim.duration - (now - n->style_anim.start));
            }
            if (n->geom_anim.active) {
                timeout_min(&timeout, (int64_t)n->geom_anim.duration - (now - n->geom_anim.start));
            }
            if (n->frac_anim.active) {
                timeout_min(&timeout, (int64_t)n->frac_anim.duration - (now - n->frac_anim.start));
            }
            if (n->fade_anim.active) {
                timeout_min(&timeout, (int64_t)n->fade_anim.duration - (now - n->fade_anim.start));
            }
        }
    }

    struct tooltip *tt = &shell->tooltip;
    if (tt->active && !tt->visible) {
        timeout_min(&timeout, tt->hover_start + shell->tooltip_def.delay - now);
    }

    return timeout;
}

void scene_scroll(struct shell *shell, struct output *output, struct node *node,
                  uint32_t axis, wl_fixed_t value) {
    if (!shell->lua || node->scroll_ref == LUA_NOREF) {
        return;
    }

    lua_rawgeti(shell->lua, LUA_REGISTRYINDEX, node->scroll_ref);
    lua_pushstring(shell->lua, output->name);
    lua_pushstring(shell->lua, node->name);
    lua_pushinteger(shell->lua, (lua_Integer)axis);
    lua_pushnumber(shell->lua, wl_fixed_to_double(value));

    if (lua_pcall(shell->lua, 4, 0, 0) != LUA_OK) {
        fprintf(stderr, "vult-overlay: scroll: %s\n", lua_tostring(shell->lua, -1));
        lua_pop(shell->lua, 1);
    }
}
