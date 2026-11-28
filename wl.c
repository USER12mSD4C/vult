#include "shell.h"
#include "protocols/wlr-layer-shell-unstable-v1-client-protocol.h"
#include "protocols/xdg-output-unstable-v1-client-protocol.h"
#include "protocols/xdg-shell-client-protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "protocols/viewporter-client-protocol.h"
#include "protocols/fractional-scale-v1-client-protocol.h"

static void destroy_reserve_surface(struct output *output);
static void output_release_resources(struct output *output);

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

static void layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *surface,
                                     uint32_t serial, uint32_t width, uint32_t height) {
    struct output *output = data;
    struct shell *shell = output->shell;

    zwlr_layer_surface_v1_ack_configure(surface, serial);

    if (width == 0 || height == 0) {
        return;
    }

    bool resized = output->width != (int)width || output->height != (int)height;
    output->width = width;
    output->height = height;
    output->configured = true;

    double s = output->fscale > 0.0 ? output->fscale : 1.0;
    int pw = (int)(width * s + 0.5);
    int ph = (int)(height * s + 0.5);
    if (pw < 1) {
        pw = 1;
    }
    if (ph < 1) {
        ph = 1;
    }

    if (output->egl_window) {
        if (resized) {
            wl_egl_window_resize(output->egl_window, pw, ph, 0, 0);
            if (output->viewport) {
                wp_viewport_set_destination(output->viewport, width, height);
            }
            scene_instantiate(shell, output, 1);
            output->region_dirty = true;
            if (shell->debug) {
                fprintf(stderr, "overlay out=%s scale=%d fscale=%.4f w=%d h=%d\n",
                        output->name, output->scale, output->fscale,
                        output->width, output->height);
            }
        }
        return;
    }

    output->egl_window = wl_egl_window_create(output->surface, pw, ph);
    if (!output->egl_window) {
        shell->running = 0;
        return;
    }

    output->egl_surface = eglCreateWindowSurface(shell->egl_display,
                                                  shell->egl_config,
                                                  (EGLNativeWindowType)output->egl_window,
                                                  NULL);
    if (output->egl_surface == EGL_NO_SURFACE) {
        shell->running = 0;
        return;
    }

    if (output->viewport) {
        wp_viewport_set_destination(output->viewport, width, height);
    }

    scene_instantiate(shell, output, 1);
    output->region_dirty = true;
}

static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
    (void)surface;
    struct output *output = data;
    output->configured = false;
    output->dirty = false;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = layer_surface_configure,
    .closed = layer_surface_closed,
};

static void output_geometry(void *data, struct wl_output *wl_output, int32_t x, int32_t y,
                             int32_t physical_width, int32_t physical_height, int32_t subpixel,
                             const char *make, const char *model, int32_t transform) {
    (void)data;
    (void)wl_output;
    (void)x;
    (void)y;
    (void)physical_width;
    (void)physical_height;
    (void)subpixel;
    (void)make;
    (void)model;
    (void)transform;
}

static void output_mode(void *data, struct wl_output *wl_output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh) {
    (void)data;
    (void)wl_output;
    (void)flags;
    (void)width;
    (void)height;
    (void)refresh;
}

static void output_done(void *data, struct wl_output *wl_output) {
    (void)data;
    (void)wl_output;
}

static void output_scale(void *data, struct wl_output *wl_output, int32_t factor) {
    (void)wl_output;
    struct output *output = data;
    output->scale = factor;
    if (!output->viewport) {
        output->fscale = factor > 0 ? (double)factor : 1.0;
        if (output->surface) {
            wl_surface_set_buffer_scale(output->surface, factor > 0 ? factor : 1);
        }
    }
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
};

static void xdg_output_logical_position(void *data, struct zxdg_output_v1 *xdg_output,
                                         int32_t x, int32_t y) {
    (void)data;
    (void)xdg_output;
    (void)x;
    (void)y;
}

static void xdg_output_logical_size(void *data, struct zxdg_output_v1 *xdg_output,
                                     int32_t width, int32_t height) {
    (void)data;
    (void)xdg_output;
    (void)width;
    (void)height;
}

static void xdg_output_done(void *data, struct zxdg_output_v1 *xdg_output) {
    (void)data;
    (void)xdg_output;
}

static void xdg_output_name(void *data, struct zxdg_output_v1 *xdg_output, const char *name) {
    (void)xdg_output;
    struct output *output = data;
    copy_str(output->name, name, NAME_LEN);
}

static void xdg_output_description(void *data, struct zxdg_output_v1 *xdg_output,
                                     const char *description) {
    (void)data;
    (void)xdg_output;
    (void)description;
}

static const struct zxdg_output_v1_listener xdg_output_listener = {
    .logical_position = xdg_output_logical_position,
    .logical_size = xdg_output_logical_size,
    .done = xdg_output_done,
    .name = xdg_output_name,
    .description = xdg_output_description,
};

static void update_hover(struct shell *shell) {
    struct node *hit = NULL;
    int pad = 3;

    if (shell->pointer_output) {
        hit = scene_hit(shell->pointer_output, shell->pointer_x, shell->pointer_y,
                        shell->pointer_reserve);

        if (!hit && shell->hover_node && shell->hover_node->reserve == shell->pointer_reserve) {
            struct node *prev = shell->hover_node;
            if (shell->pointer_x >= prev->rx - pad && shell->pointer_x < prev->rx + prev->rw + pad &&
                shell->pointer_y >= prev->ry - pad && shell->pointer_y < prev->ry + prev->rh + pad) {
                hit = prev;
            }
        }
    }

    if (hit == shell->hover_node) {
        if (hit && hit->tooltip[0] && !shell->tooltip.active) {
            copy_str(shell->tooltip.text, hit->tooltip, TEXT_LEN);
            shell->tooltip.output = shell->pointer_output;
            shell->tooltip.active = 1;
            shell->tooltip.visible = 0;
            shell->tooltip.hover_start = now_ms();
        }
        return;
    }

    if (shell->hover_node && shell->hover_output) {
        scene_hover(shell, shell->hover_output, shell->hover_node, 0);

        if (shell->hover_node != shell->press_node) {
            scene_set_state(shell, shell->hover_output, shell->hover_node, STATE_BASE);
        }
    }

    shell->hover_node = hit;
    shell->hover_output = hit ? shell->pointer_output : NULL;

    if (hit) {
        scene_hover(shell, shell->hover_output, hit, 1);

        if (hit != shell->press_node) {
            scene_set_state(shell, shell->hover_output, hit, STATE_HOVER);
        }
    }

    if (hit && hit->tooltip[0]) {
        copy_str(shell->tooltip.text, hit->tooltip, TEXT_LEN);
        shell->tooltip.output = shell->pointer_output;
        shell->tooltip.active = 1;
        shell->tooltip.visible = 0;
        shell->tooltip.hover_start = now_ms();
    } else {
        shell->tooltip.active = 0;
        shell->tooltip.visible = 0;
    }
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                           struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
    (void)serial;
    (void)pointer;
    struct shell *shell = data;

    shell->pointer_output = NULL;
    shell->pointer_reserve = 0;
    for (int i = 0; i < shell->output_count; i++) {
        if (shell->outputs[i].surface == surface) {
            shell->pointer_output = &shell->outputs[i];
            shell->pointer_reserve = 0;
            break;
        }
        if (shell->outputs[i].reserve_surface == surface) {
            shell->pointer_output = &shell->outputs[i];
            shell->pointer_reserve = 1;
            break;
        }
    }

    shell->pointer_x = wl_fixed_to_int(sx);
    shell->pointer_y = wl_fixed_to_int(sy);

    update_hover(shell);
}

static void frac_preferred_scale(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    (void)fs;
    struct output *output = data;
    double ns = (double)scale / 120.0;

    if (ns <= 0.0 || output->fscale == ns) {
        return;
    }

    output->fscale = ns;

    if (!output->viewport || !output->configured || !output->egl_window) {
        return;
    }

    int pw = (int)(output->width * ns + 0.5);
    int ph = (int)(output->height * ns + 0.5);
    if (pw < 1 || ph < 1) {
        return;
    }

    wl_egl_window_resize(output->egl_window, pw, ph, 0, 0);
    wp_viewport_set_destination(output->viewport, output->width, output->height);
    scene_scale_changed(output->shell, output);
}

static const struct wp_fractional_scale_v1_listener frac_listener = {
    .preferred_scale = frac_preferred_scale,
};

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
                           struct wl_surface *surface) {
    (void)pointer;
    (void)serial;
    (void)surface;
    struct shell *shell = data;

    if (shell->hover_node && shell->hover_output) {
        scene_hover(shell, shell->hover_output, shell->hover_node, 0);

        if (shell->hover_node != shell->press_node) {
            scene_set_state(shell, shell->hover_output, shell->hover_node, STATE_BASE);
        }
    }

    shell->hover_node = NULL;
    shell->hover_output = NULL;
    shell->pointer_output = NULL;
    shell->tooltip.active = 0;
    shell->tooltip.visible = 0;
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                            wl_fixed_t sx, wl_fixed_t sy) {
    (void)pointer;
    (void)time;
    struct shell *shell = data;
    shell->pointer_x = wl_fixed_to_int(sx);
    shell->pointer_y = wl_fixed_to_int(sy);

    update_hover(shell);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                            uint32_t time, uint32_t button, uint32_t state) {
    (void)pointer;
    (void)serial;
    (void)time;
    struct shell *shell = data;

    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        struct node *hit = shell->pointer_output
            ? scene_hit(shell->pointer_output, shell->pointer_x, shell->pointer_y,
                        shell->pointer_reserve)
            : NULL;

        if (hit) {
            shell->press_node = hit;
            shell->press_output = shell->pointer_output;
            scene_set_state(shell, shell->press_output, hit, STATE_PRESS);
            scene_click(shell, shell->press_output, hit, button,
                        shell->pointer_x, shell->pointer_y);
        }
        return;
    }

    if (shell->press_node && shell->press_output) {
        scene_set_state(shell, shell->press_output, shell->press_node,
                        shell->press_node == shell->hover_node ? STATE_HOVER : STATE_BASE);
        shell->press_node = NULL;
        shell->press_output = NULL;
    }
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
                          uint32_t axis, wl_fixed_t value) {
    (void)pointer;
    (void)time;
    struct shell *shell = data;

    if (!shell->pointer_output) {
        return;
    }

    struct node *hit = scene_hit(shell->pointer_output, shell->pointer_x, shell->pointer_y,
                                 shell->pointer_reserve);
    if (hit) {
        scene_scroll(shell, shell->pointer_output, hit, axis, value);
    }
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    struct shell *shell = data;

    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !shell->pointer) {
        shell->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(shell->pointer, &pointer_listener, shell);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && shell->pointer) {
        wl_pointer_destroy(shell->pointer);
        shell->pointer = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void registry_global(void *data, struct wl_registry *registry, uint32_t name,
                             const char *interface, uint32_t version) {
    struct shell *shell = data;
    uint32_t bind_version;

    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        bind_version = version < 4 ? version : 4;
        shell->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, bind_version);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        bind_version = version < 4 ? version : 4;
        shell->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, bind_version);
    } else if (strcmp(interface, zxdg_output_manager_v1_interface.name) == 0) {
        bind_version = version < 3 ? version : 3;
        shell->xdg_output_manager = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, bind_version);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        bind_version = version < 2 ? version : 2;
        shell->seat = wl_registry_bind(registry, name, &wl_seat_interface, bind_version);
        wl_seat_add_listener(shell->seat, &seat_listener, shell);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        if (shell->output_count >= MAX_OUTPUTS) {
            return;
        }
        if (shell->output_count == shell->output_capacity) {
            int cap = shell->output_capacity > 0 ? shell->output_capacity * 2 : 2;
            struct output *p = realloc(shell->outputs, (size_t)cap * sizeof(*p));
            if (!p) {
                return;
            }
            memset(p + shell->output_capacity, 0,
                   (size_t)(cap - shell->output_capacity) * sizeof(*p));
            shell->outputs = p;
            shell->output_capacity = cap;
            shell->pointer_output = NULL;
            shell->hover_node = NULL;
            shell->hover_output = NULL;
            shell->press_node = NULL;
            shell->press_output = NULL;
            shell->tooltip.output = NULL;
        }
        struct output *output = &shell->outputs[shell->output_count++];
        memset(output, 0, sizeof(*output));
        output->shell = shell;
        output->registry_name = name;
        bind_version = version < 3 ? version : 3;
        output->wl_output = wl_registry_bind(registry, name, &wl_output_interface, bind_version);
        wl_output_add_listener(output->wl_output, &output_listener, output);
    } else if (strcmp(interface, wp_viewporter_interface.name) == 0) {
        shell->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
    } else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        shell->frac_manager = wl_registry_bind(registry, name, &wp_fractional_scale_manager_v1_interface, 1);
    }
}

static void output_release_resources(struct output *output) {
    struct shell *shell = output->shell;

    if (output->egl_surface != EGL_NO_SURFACE) {
        eglDestroySurface(shell->egl_display, output->egl_surface);
        output->egl_surface = EGL_NO_SURFACE;
    }
    if (output->egl_window) {
        wl_egl_window_destroy(output->egl_window);
        output->egl_window = NULL;
    }
    destroy_reserve_surface(output);
    if (output->layer_surface) {
        zwlr_layer_surface_v1_destroy(output->layer_surface);
        output->layer_surface = NULL;
    }
    if (output->frac_scale) {
        wp_fractional_scale_v1_destroy(output->frac_scale);
        output->frac_scale = NULL;
    }
    if (output->viewport) {
        wp_viewport_destroy(output->viewport);
        output->viewport = NULL;
    }
    if (output->xdg_output) {
        zxdg_output_v1_destroy(output->xdg_output);
        output->xdg_output = NULL;
    }
    if (output->surface) {
        wl_surface_destroy(output->surface);
        output->surface = NULL;
    }
    if (output->wl_output) {
        wl_output_destroy(output->wl_output);
        output->wl_output = NULL;
    }
    output->configured = false;
    output->dirty = false;
}

static void remove_output(struct shell *shell, uint32_t name) {
    int idx = -1;
    for (int i = 0; i < shell->output_count; i++) {
        if (shell->outputs[i].registry_name == name) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        return;
    }

    struct output *output = &shell->outputs[idx];
    sources_output_removed(shell, idx);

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

    output_release_resources(output);

    shell->pointer_output = NULL;
    shell->pointer_reserve = 0;
    shell->hover_node = NULL;
    shell->hover_output = NULL;
    shell->press_node = NULL;
    shell->press_output = NULL;
    shell->tooltip.active = 0;
    shell->tooltip.visible = 0;
    shell->tooltip.output = NULL;

    if (idx + 1 < shell->output_count) {
        memmove(&shell->outputs[idx], &shell->outputs[idx + 1],
                (size_t)(shell->output_count - idx - 1) * sizeof(*shell->outputs));
    }
    shell->output_count--;
    memset(&shell->outputs[shell->output_count], 0, sizeof(*shell->outputs));
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)registry;
    struct shell *shell = data;
    remove_output(shell, name);
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

void wl_update_exclusive_zone(struct output *output);

static void reserve_configure(void *data, struct zwlr_layer_surface_v1 *surface,
                              uint32_t serial, uint32_t width, uint32_t height);
static void reserve_closed(void *data, struct zwlr_layer_surface_v1 *surface);

static const struct zwlr_layer_surface_v1_listener reserve_listener = {
    .configure = reserve_configure,
    .closed = reserve_closed,
};

static int32_t reserve_zone_for_spec(struct shell *shell, struct output *output) {
    struct scene_spec *spec = NULL;
    struct scene_spec *fb = NULL;

    for (int i = 0; i < shell->spec_count; i++) {
        if (strcmp(shell->specs[i].key, output->name) == 0) {
            spec = &shell->specs[i];
            break;
        }
        if (strcmp(shell->specs[i].key, "*") == 0) {
            fb = &shell->specs[i];
        }
    }

    if (!spec) {
        spec = fb;
    }

    if (!spec) {
        return 0;
    }

    int64_t maxb = 0;

    for (int i = 0; i < spec->count; i++) {
        struct node_spec *n = &spec->nodes[i];
        if (n->parent != -1 || !n->reserve || n->popup) {
            continue;
        }

        int32_t y = n->y.pct ? 0 : n->y.i;
        int32_t h = (n->h.is_auto || n->h.pct) ? 0 : n->h.i;
        int64_t b = (int64_t)y + (int64_t)h;

        if (b > maxb) {
            maxb = b;
        }
    }

    if (maxb > INT32_MAX) {
        maxb = INT32_MAX;
    }

    return (int32_t)maxb;
}

static void create_overlay_surface(struct output *output) {
    struct shell *shell = output->shell;
    struct wl_region *input_region;

    output->surface = wl_compositor_create_surface(shell->compositor);
    output->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        shell->layer_shell,
        output->surface,
        output->wl_output,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
        "vult-overlay"
    );

    zwlr_layer_surface_v1_set_size(output->layer_surface, 0, 0);
    zwlr_layer_surface_v1_set_anchor(output->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_keyboard_interactivity(output->layer_surface,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);

    input_region = wl_compositor_create_region(shell->compositor);
    wl_surface_set_input_region(output->surface, input_region);
    wl_region_destroy(input_region);

    output->fscale = output->scale > 0 ? (double)output->scale : 1.0;

    if (shell->viewporter && shell->frac_manager) {
        output->viewport = wp_viewporter_get_viewport(shell->viewporter, output->surface);
        output->frac_scale = wp_fractional_scale_manager_v1_get_fractional_scale(
            shell->frac_manager, output->surface);
        if (output->viewport && output->frac_scale) {
            wp_fractional_scale_v1_add_listener(output->frac_scale, &frac_listener, output);
        } else {
            if (output->viewport) {
                wp_viewport_destroy(output->viewport);
                output->viewport = NULL;
            }
            if (output->frac_scale) {
                wp_fractional_scale_v1_destroy(output->frac_scale);
                output->frac_scale = NULL;
            }
            wl_surface_set_buffer_scale(output->surface, output->scale > 0 ? output->scale : 1);
        }
    } else {
        wl_surface_set_buffer_scale(output->surface, output->scale > 0 ? output->scale : 1);
    }

    zwlr_layer_surface_v1_add_listener(output->layer_surface, &layer_surface_listener, output);
    wl_surface_commit(output->surface);

    /* The reserve surface may be created later when the config reloads. */
    wl_update_exclusive_zone(output);
}

static void reserve_configure(void *data, struct zwlr_layer_surface_v1 *surface,
                              uint32_t serial, uint32_t width, uint32_t height) {
    struct output *output = data;
    struct shell *shell = output->shell;

    zwlr_layer_surface_v1_ack_configure(surface, serial);

    if (width == 0 || height == 0) {
        return;
    }

    bool resized = output->reserve_width != (int)width || output->reserve_height != (int)height;
    output->reserve_width = width;
    output->reserve_height = height;
    output->reserve_configured = true;

    int sc = output->scale > 0 ? output->scale : 1;
    int pw = width * sc;
    int ph = height * sc;
    if (pw < 1) {
        pw = 1;
    }
    if (ph < 1) {
        ph = 1;
    }

    if (output->reserve_egl_window) {
        if (resized) {
            wl_egl_window_resize(output->reserve_egl_window, pw, ph, 0, 0);
            scene_instantiate(shell, output, 1);
            output->reserve_region_dirty = true;
            if (shell->debug) {
                fprintf(stderr, "reserve out=%s scale=%d rw=%d rh=%d\n",
                        output->name, output->scale,
                        output->reserve_width, output->reserve_height);
            }
        }
        return;
    }

    output->reserve_egl_window = wl_egl_window_create(output->reserve_surface, pw, ph);
    if (!output->reserve_egl_window) {
        shell->running = 0;
        return;
    }

    output->reserve_egl_surface = eglCreateWindowSurface(shell->egl_display,
                                                         shell->egl_config,
                                                         (EGLNativeWindowType)output->reserve_egl_window,
                                                         NULL);
    if (output->reserve_egl_surface == EGL_NO_SURFACE) {
        shell->running = 0;
        return;
    }

    scene_instantiate(shell, output, 1);
    output->reserve_region_dirty = true;
}

static void reserve_closed(void *data, struct zwlr_layer_surface_v1 *surface) {
    (void)surface;
    struct output *output = data;
    /* The compositor tore this surface down (e.g. output unplugged). Drop the
       stale proxies so a later zone update can recreate it cleanly. */
    destroy_reserve_surface(output);
}

static void destroy_reserve_surface(struct output *output) {
    struct shell *shell = output->shell;

    if (output->reserve_egl_surface != EGL_NO_SURFACE) {
        eglDestroySurface(shell->egl_display, output->reserve_egl_surface);
        output->reserve_egl_surface = EGL_NO_SURFACE;
    }
    if (output->reserve_egl_window) {
        wl_egl_window_destroy(output->reserve_egl_window);
        output->reserve_egl_window = NULL;
    }
    if (output->reserve_layer) {
        zwlr_layer_surface_v1_destroy(output->reserve_layer);
        output->reserve_layer = NULL;
    }
    if (output->reserve_surface) {
        wl_surface_destroy(output->reserve_surface);
        output->reserve_surface = NULL;
    }

    output->reserve_width = 0;
    output->reserve_height = 0;
    output->reserve_configured = false;
    output->reserve_dirty = false;
    output->reserve_region_dirty = false;
}

static void ensure_reserve_surface(struct output *output, int32_t zone) {
    struct shell *shell = output->shell;

    if (output->reserve_layer) {
        return;
    }

    int sc = output->scale > 0 ? output->scale : 1;
    output->reserve_surface = wl_compositor_create_surface(shell->compositor);
    output->reserve_layer = zwlr_layer_shell_v1_get_layer_surface(
        shell->layer_shell, output->reserve_surface, output->wl_output,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "vult-reserve");

    /* Anchor is TOP|LEFT|RIGHT only, so a zero height is invalid. Set the
       size before the first commit, otherwise compositors such as Hyprland
       kill the surface with "y == 0 but anchor doesn't have top and bottom". */
    zwlr_layer_surface_v1_set_size(output->reserve_layer, 0, (uint32_t)zone);
    zwlr_layer_surface_v1_set_anchor(output->reserve_layer,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_keyboard_interactivity(output->reserve_layer,
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);

    struct wl_region *ri = wl_compositor_create_region(shell->compositor);
    wl_surface_set_input_region(output->reserve_surface, ri);
    wl_region_destroy(ri);

    wl_surface_set_buffer_scale(output->reserve_surface, sc);
    zwlr_layer_surface_v1_add_listener(output->reserve_layer, &reserve_listener, output);
    wl_surface_commit(output->reserve_surface);
}

void wl_update_exclusive_zone(struct output *output) {
    struct shell *shell = output->shell;
    int32_t zone = reserve_zone_for_spec(shell, output);
    output->exclusive_zone = zone;

    if (zone <= 0) {
        destroy_reserve_surface(output);
        return;
    }

    ensure_reserve_surface(output, zone);
    zwlr_layer_surface_v1_set_size(output->reserve_layer, 0, (uint32_t)zone);
    zwlr_layer_surface_v1_set_exclusive_zone(output->reserve_layer, zone);
    wl_surface_commit(output->reserve_surface);
}

static void add_region_rect(struct wl_region *region, int32_t x, int32_t y, int32_t w, int32_t h,
                            int32_t sw, int32_t sh) {
    if (w <= 0 || h <= 0) {
        return;
    }

    if (sw <= 0) {
        sw = 1;
    }

    if (sh <= 0) {
        sh = 1;
    }

    if (x < 0) {
        w += x;
        x = 0;
    }

    if (y < 0) {
        h += y;
        y = 0;
    }

    if (w <= 0 || h <= 0) {
        return;
    }

    if (x >= sw || y >= sh) {
        return;
    }

    if (x + w > sw) {
        w = sw - x;
    }

    if (y + h > sh) {
        h = sh - y;
    }

    if (w > 0 && h > 0) {
        wl_region_add(region, x, y, w, h);
    }
}

void wl_update_input_region(struct output *output) {
    struct shell *shell = output->shell;
    struct wl_region *region = wl_compositor_create_region(shell->compositor);

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        if (!n->interactive || n->reserve) {
            continue;
        }

        if (!scene_node_visible(output, n)) {
            continue;
        }

        add_region_rect(region, n->rx, n->ry, n->rw, n->rh, output->width, output->height);
    }

    wl_surface_set_input_region(output->surface, region);
    wl_region_destroy(region);
    wl_surface_commit(output->surface);
    output->region_dirty = false;
}

void wl_update_reserve_input_region(struct output *output) {
    struct shell *shell = output->shell;
    struct wl_region *region = wl_compositor_create_region(shell->compositor);

    for (int i = 0; i < output->node_count; i++) {
        struct node *n = &output->nodes[i];

        if (!n->interactive || !n->reserve) {
            continue;
        }

        if (!scene_node_visible(output, n)) {
            continue;
        }

        add_region_rect(region, n->rx, n->ry, n->rw, n->rh,
                        output->reserve_width, output->reserve_height);
    }

    wl_surface_set_input_region(output->reserve_surface, region);
    wl_region_destroy(region);
    wl_surface_commit(output->reserve_surface);
    output->reserve_region_dirty = false;
}

int wl_init(struct shell *shell) {
    shell->display = wl_display_connect(NULL);
    if (!shell->display) {
        return -1;
    }

    shell->registry = wl_display_get_registry(shell->display);
    wl_registry_add_listener(shell->registry, &registry_listener, shell);
    wl_display_roundtrip(shell->display);

    if (!shell->compositor || !shell->layer_shell) {
        return -1;
    }

    if (shell->xdg_output_manager) {
        for (int i = 0; i < shell->output_count; i++) {
            struct output *output = &shell->outputs[i];
            output->xdg_output = zxdg_output_manager_v1_get_xdg_output(
                shell->xdg_output_manager,
                output->wl_output
            );
            zxdg_output_v1_add_listener(output->xdg_output, &xdg_output_listener, output);
        }
        wl_display_roundtrip(shell->display);
    }

    wl_display_roundtrip(shell->display);

    return 0;
}

int wl_create_overlays(struct shell *shell) {
    if (!shell->compositor || !shell->layer_shell) {
        return -1;
    }

    for (int i = 0; i < shell->output_count; i++) {
        create_overlay_surface(&shell->outputs[i]);
    }

    return 0;
}

void wl_cleanup(struct shell *shell) {
    if (shell->pointer) {
        wl_pointer_destroy(shell->pointer);
        shell->pointer = NULL;
    }
    if (shell->seat) {
        wl_seat_destroy(shell->seat);
        shell->seat = NULL;
    }

    for (int i = 0; i < shell->output_count; i++) {
        output_release_resources(&shell->outputs[i]);
    }
    free(shell->outputs);
    shell->outputs = NULL;
    shell->output_count = 0;
    shell->output_capacity = 0;

    if (shell->layer_shell) {
        zwlr_layer_shell_v1_destroy(shell->layer_shell);
        shell->layer_shell = NULL;
    }
    if (shell->xdg_output_manager) {
        zxdg_output_manager_v1_destroy(shell->xdg_output_manager);
        shell->xdg_output_manager = NULL;
    }
    if (shell->compositor) {
        wl_compositor_destroy(shell->compositor);
        shell->compositor = NULL;
    }
    if (shell->registry) {
        wl_registry_destroy(shell->registry);
        shell->registry = NULL;
    }
    if (shell->display) {
        wl_display_disconnect(shell->display);
        shell->display = NULL;
    }
}
