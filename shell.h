#pragma once

#include <wayland-client.h>
#include <wayland-egl.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <poll.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <fontconfig/fontconfig.h>

#define MAX_OUTPUTS 8
#define MAX_NODES 256
#define MAX_SPECS 8
#define MAX_TEXTURES 64
#define MAX_FACES 32
#define MAX_INSTANCES 2048
#define MAX_SOURCES 64
#define GLYPH_CACHE 4096
#define NAME_LEN 64
#define PATH_LEN 4096
#define IMAGE_LEN 512
#define TEXT_LEN 256
#define FONT_LEN 64
#define ANIM_FLOATS 17

enum node_shape {
    SHAPE_RECT = 0,
    SHAPE_ELLIPSE = 1,
    SHAPE_TRIANGLE = 3,
    SHAPE_IMAGE = 4,
    SHAPE_TEXT = 5,
    SHAPE_PROGRESS = 6,
};

enum pack_mode {
    PACK_NONE = 0,
    PACK_LEFT = 1,
    PACK_RIGHT = 2,
    PACK_CENTER = 3,
};

enum node_state {
    STATE_BASE = 0,
    STATE_HOVER = 1,
    STATE_PRESS = 2,
};

enum align_mode {
    ALIGN_LEFT = 0,
    ALIGN_CENTER = 1,
    ALIGN_RIGHT = 2,
    ALIGN_TOP = 0,
    ALIGN_BOTTOM = 2,
};

enum drawer_mode {
    DRAWER_NONE = 0,
    DRAWER_HORIZONTAL = 1,
    DRAWER_VERTICAL = 2,
};

enum popup_side {
    POPUP_BOTTOM = 0,
    POPUP_TOP = 1,
    POPUP_LEFT = 2,
    POPUP_RIGHT = 3,
};

enum easing_mode {
    EASE_SMOOTH = 0,
    EASE_LINEAR = 1,
    EASE_EASE_IN_OUT = 2,
    EASE_SPRING = 3,
};

enum anim_field {
    ANIM_R = 0,
    ANIM_G = 1,
    ANIM_B = 2,
    ANIM_A = 3,
    ANIM_BR = 4,
    ANIM_BG = 5,
    ANIM_BB = 6,
    ANIM_BA = 7,
    ANIM_RADIUS = 8,
    ANIM_BORDER = 9,
    ANIM_X = 10,
    ANIM_Y = 11,
    ANIM_W = 12,
    ANIM_H = 13,
    ANIM_OPACITY = 14,
    ANIM_FRACTION = 15,
    ANIM_FADE = 16,
};

#define ANIM_MASK_STYLE ((1u << 10) - 1u)
#define ANIM_MASK_GEOM ((1u << ANIM_X) | (1u << ANIM_Y) | (1u << ANIM_W) | (1u << ANIM_H) | (1u << ANIM_OPACITY))
#define ANIM_MASK_FRACTION (1u << ANIM_FRACTION)
#define ANIM_MASK_FADE (1u << ANIM_FADE)

struct val {
    bool is_auto;
    bool pct;
    double f;
    int32_t off;
    int32_t i;
};

struct style {
    uint32_t color;
    uint32_t border_color;
    int32_t radius;
    int32_t border;
};

struct anim_channel {
    float cur[ANIM_FLOATS];
    float from[ANIM_FLOATS];
    float to[ANIM_FLOATS];
    int64_t start;
    int32_t duration;
    int easing;
    uint32_t mask;
    int active;
};

struct tooltip_spec {
    int32_t delay;
    char font[FONT_LEN];
    int32_t size;
    int32_t padding;
    int32_t max_width;
    uint32_t color;
    uint32_t background;
    uint32_t border_color;
    int32_t border;
    int32_t radius;
    int32_t offset_x;
    int32_t offset_y;
};

struct node_spec {
    char name[NAME_LEN];
    int parent;
    struct val x;
    struct val y;
    struct val w;
    struct val h;
    struct style styles[3];
    int shape;
    bool interactive;
    int click_ref;
    int scroll_ref;
    int style_ref;
    int data_ref;
    int hover_ref;
    char image[IMAGE_LEN];
    char text[TEXT_LEN];
    char font[FONT_LEN];
    int32_t font_size;
    int align_h;
    int align_v;
    char *cmd;
    int32_t interval;
    int is_stream;
    int32_t anim_ms;
    int32_t geom_anim_ms;
    int pack;
    int32_t gap;
    int32_t min_w;
    int32_t min_h;
    char tooltip[TEXT_LEN];
    int reserve;
    int32_t radius_top;
    int32_t radius_bottom;
    int no_top_border;
    int open;
    int popup;
    int drawer;
    char anchor[NAME_LEN];
    int side;
    int32_t offset;
    int32_t closed_offset;
    int32_t margin;
    int32_t closed_w;
    int32_t closed_h;
    int style_easing;
    int geom_easing;
    float fraction;
    int fraction_auto;
};

struct scene_spec {
    char key[NAME_LEN];
    struct node_spec *nodes;
    int count;
    int capacity;
    int32_t exclusive_zone;
};

struct node {
    char name[NAME_LEN];
    int parent;
    struct val vx;
    struct val vy;
    struct val vw;
    struct val vh;
    struct style base_styles[3];
    struct style styles[3];
    int shape;
    bool interactive;
    int click_ref;
    int scroll_ref;
    int style_ref;
    int data_ref;
    int hover_ref;
    int tex;
    char image[IMAGE_LEN];
    char art_track[TEXT_LEN];
    int32_t art_best_w;
    int32_t art_best_h;
    uint8_t state;
    int32_t rx;
    int32_t ry;
    int32_t rw;
    int32_t rh;
    char text[TEXT_LEN];
    char font[FONT_LEN];
    int32_t font_size;
    int align_h;
    int align_v;
    char *cmd;
    int32_t interval;
    int is_stream;
    struct anim_channel style_anim;
    struct anim_channel geom_anim;
    struct anim_channel frac_anim;
    struct anim_channel fade_anim;
    int pack;
    int32_t gap;
    int32_t min_w;
    int32_t min_h;
    int w_auto;
    int h_auto;
    int32_t ox;
    int32_t tw;
    int32_t th;
    int32_t tx;
    int32_t ty;
    int32_t asc;
    char tooltip[TEXT_LEN];
    int reserve;
    int32_t radius_top;
    int32_t radius_bottom;
    int no_top_border;
    int64_t hover_start;
    int measure_dirty;
    int open;
    int visible;
    int popup;
    int drawer;
    int side;
    int anchor;
    char anchor_name[NAME_LEN];
    int anchor_locked;
    int32_t anchor_x;
    int32_t anchor_y;
    int32_t anchor_w;
    int32_t anchor_h;
    int closing;
    int32_t offset;
    int32_t closed_offset;
    int32_t margin;
    int32_t open_w;
    int32_t open_h;
    int32_t closed_w;
    int32_t closed_h;
    int32_t style_duration;
    int32_t geom_duration;
    int style_easing;
    int geom_easing;
    float fraction;
    int fraction_auto;
    float eff_alpha;
    int style_dirty;
};

struct output {
    struct shell *shell;
    struct wl_output *wl_output;
    struct zxdg_output_v1 *xdg_output;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_surface *surface;
    struct wl_egl_window *egl_window;
    EGLSurface egl_surface;
    struct wp_fractional_scale_v1 *frac_scale;
    struct wp_viewport *viewport;
    int width;
    int height;
    bool configured;
    bool dirty;
    struct zwlr_layer_surface_v1 *reserve_layer;
    struct wl_surface *reserve_surface;
    struct wl_egl_window *reserve_egl_window;
    EGLSurface reserve_egl_surface;
    int reserve_width;
    int reserve_height;
    bool reserve_configured;
    bool reserve_dirty;
    bool region_dirty;
    bool reserve_region_dirty;
    char name[NAME_LEN];
    int scale;
    double fscale;
    int32_t exclusive_zone;
    struct node *nodes;
    int node_count;
    int node_capacity;
    uint32_t registry_name;
};

struct texture {
    GLuint id;
    char path[IMAGE_LEN];
    int w;
    int h;
    int refs;
};

struct glyph_entry {
    int used;
    int face_slot;
    uint32_t cp;
    float u0;
    float v0;
    float u1;
    float v1;
    int32_t w;
    int32_t h;
    int32_t bx;
    int32_t by;
    int32_t adv;
    int color;
};

struct face_entry {
    char family[FONT_LEN];
    int32_t size;
    FT_Face face;
};

struct tooltip {
    int active;
    int visible;
    char text[TEXT_LEN];
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    int32_t asc;
    struct output *output;
    int64_t hover_start;
    int reserve;
};

struct source {
    int used;
    int fd;
    pid_t pid;
    int output_idx;
    int node_idx;
    int is_stream;
    int32_t interval;
    int64_t deadline;
    char *cmd;
    char buf[4096];
    int buf_len;
};

struct cp_fb {
    int used;
    uint32_t cp;
    int32_t size;
    int slot;
};

struct shell {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct zxdg_output_manager_v1 *xdg_output_manager;
    struct wl_shm *shm;
    struct wp_viewporter *viewporter;
    struct wp_fractional_scale_manager_v1 *frac_manager;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct tooltip tooltip;
    struct tooltip_spec tooltip_def;

    struct output *outputs;
    int output_count;
    int output_capacity;
    struct output *pointer_output;
    int32_t pointer_x;
    int32_t pointer_y;
    int pointer_reserve;

    struct node *hover_node;
    struct output *hover_output;
    struct node *press_node;
    struct output *press_output;

    EGLDisplay egl_display;
    EGLContext egl_context;
    EGLConfig egl_config;
    GLuint shader_program;
    GLint u_resolution_loc;
    GLint u_tex_loc;
    GLuint quad_vbo;
    GLuint instance_vbo;
    GLuint dummy_tex;
    struct texture textures[MAX_TEXTURES];
    int texture_count;

    FT_Library ft;
    struct face_entry faces[MAX_FACES];
    int face_count;
    GLuint atlas_tex;
    int32_t atlas_x;
    int32_t atlas_y;
    int32_t atlas_row;
    struct glyph_entry glyph_cache[GLYPH_CACHE];
    struct cp_fb cp_fb[2048];

    struct source sources[MAX_SOURCES];

    lua_State *lua;
    struct scene_spec *specs;
    int spec_count;
    int spec_capacity;
    char config_path[PATH_LEN];
    char config_name[NAME_LEN];
    int inotify_fd;
    int inotify_wd;
    int64_t reload_at;
    int debug;

    int running;
    volatile sig_atomic_t reload;
};

int64_t now_ms(void);

int shell_init(struct shell *shell);
void shell_run(struct shell *shell);
void shell_cleanup(struct shell *shell);

int wl_init(struct shell *shell);
int wl_create_overlays(struct shell *shell);
void wl_cleanup(struct shell *shell);
void wl_update_input_region(struct output *output);
void wl_update_reserve_input_region(struct output *output);
void wl_update_exclusive_zone(struct output *output);

int render_init(struct shell *shell);
void render_frame(struct output *output);
void render_cleanup(struct shell *shell);
int texture_acquire(struct shell *shell, const char *path);
void texture_release(struct shell *shell, int idx);
void texture_clear(struct shell *shell);

int scene_init(struct shell *shell);
int scene_load(struct shell *shell);
void scene_instantiate(struct shell *shell, struct output *output, int preserve);
struct node *scene_hit(struct output *output, int32_t x, int32_t y, int reserve_only);
int scene_node_visible(struct output *output, struct node *node);
void scene_click(struct shell *shell, struct output *output, struct node *node,
                 uint32_t button, int32_t x, int32_t y);
void scene_scroll(struct shell *shell, struct output *output, struct node *node,
                  uint32_t axis, wl_fixed_t value);
void scene_cleanup(struct shell *shell);
void scene_set_state(struct shell *shell, struct output *output, struct node *node, int state);
void scene_hover(struct shell *shell, struct output *output, struct node *node, int entered);
void scene_set_open(struct shell *shell, struct output *output, struct node *node, int open);
void scene_toggle(struct shell *shell, struct output *output, struct node *node);
void scene_set_fraction(struct shell *shell, struct output *output, struct node *node, float fraction);
void scene_set_image(struct shell *shell, struct output *output, struct node *node, const char *path);
void scene_data(struct shell *shell, struct output *output, struct node *node, const char *line);
void scene_text_changed(struct shell *shell, struct output *output, struct node *node);
void scene_layout(struct shell *shell, struct output *output);
void scene_scale_changed(struct shell *shell, struct output *output);
void scene_anim_tick(struct shell *shell, int64_t now);
int scene_anim_active(struct shell *shell);
int scene_next_timeout(struct shell *shell, int64_t now);
void style_to_floats(const struct style *st, float *out);

void sources_rebuild(struct shell *shell);
void sources_sync_output(struct shell *shell, struct output *output);
void sources_tick(struct shell *shell, int64_t now);
void sources_event(struct shell *shell, int fd);
void sources_stop_all(struct shell *shell);
void sources_output_removed(struct shell *shell, int oidx);

int32_t render_measure_text(struct shell *shell, const char *font, int32_t size_px,
                            const char *text, int32_t *asc, int32_t *desc);
