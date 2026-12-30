#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

// Minimal xdg-shell & xdg-decoration interface descriptors for libwayland-client.
extern const struct wl_interface xdg_wm_base_interface;
extern const struct wl_interface xdg_surface_interface;
extern const struct wl_interface xdg_toplevel_interface;
extern const struct wl_interface zxdg_decoration_manager_v1_interface;
extern const struct wl_interface zxdg_toplevel_decoration_v1_interface;

static const struct wl_interface* types_xdg_surface[] = {&xdg_surface_interface, &wl_surface_interface};
static const struct wl_interface* types_xdg_toplevel[] = {&xdg_toplevel_interface};
static const struct wl_interface* types_deco[] = {&zxdg_toplevel_decoration_v1_interface, &xdg_toplevel_interface};
static const struct wl_interface* types_null[] = {NULL, NULL, NULL, NULL};

static const struct wl_message xdg_wm_base_reqs[] = {
    {"destroy", "", types_null},
    {"create_positioner", "n", types_null},
    {"get_xdg_surface", "no", types_xdg_surface},
    {"pong", "u", types_null},
};
static const struct wl_message xdg_wm_base_evs[] = {
    {"ping", "u", types_null},
};
const struct wl_interface xdg_wm_base_interface = {"xdg_wm_base", 3, 4, xdg_wm_base_reqs, 1, xdg_wm_base_evs};

static const struct wl_message xdg_surface_reqs[] = {
    {"destroy", "", types_null},
    {"get_toplevel", "n", types_xdg_toplevel},
    {"get_popup", "n?oo", types_null},
    {"set_window_geometry", "iiii", types_null},
    {"ack_configure", "u", types_null},
};
static const struct wl_message xdg_surface_evs[] = {
    {"configure", "u", types_null},
};
const struct wl_interface xdg_surface_interface = {"xdg_surface", 3, 5, xdg_surface_reqs, 1, xdg_surface_evs};

static const struct wl_message xdg_toplevel_reqs[] = {
    {"destroy", "", types_null},
    {"set_parent", "?o", types_null},
    {"set_title", "s", types_null},
    {"set_app_id", "s", types_null},
};
static const struct wl_message xdg_toplevel_evs[] = {
    {"configure", "iia", types_null},
    {"close", "", types_null},
};
const struct wl_interface xdg_toplevel_interface = {"xdg_toplevel", 3, 4, xdg_toplevel_reqs, 2, xdg_toplevel_evs};

static const struct wl_message deco_mgr_reqs[] = {
    {"destroy", "", types_null},
    {"get_toplevel_decoration", "no", types_deco},
};
const struct wl_interface zxdg_decoration_manager_v1_interface = {"zxdg_decoration_manager_v1", 1, 2, deco_mgr_reqs, 0, NULL};

static const struct wl_message deco_reqs[] = {
    {"destroy", "", types_null},
    {"set_mode", "u", types_null},
    {"unset_mode", "", types_null},
};
static const struct wl_message deco_evs[] = {
    {"configure", "u", types_null},
};
const struct wl_interface zxdg_toplevel_decoration_v1_interface = {"zxdg_toplevel_decoration_v1", 1, 3, deco_reqs, 1, deco_evs};

struct App {
    struct wl_display* display;
    struct wl_compositor* compositor;
    struct wl_shm* shm;
    struct wl_proxy* wm_base;
    struct wl_seat* seat;
    struct wl_data_device_manager* ddm;
    struct wl_proxy* deco_mgr;
    struct wl_surface* surface;
    struct wl_proxy* xdg_surface;
    struct wl_proxy* toplevel;
    struct wl_pointer* pointer;
    struct wl_keyboard* keyboard;
    struct wl_data_device* data_dev;

    struct xkb_context* xkb_ctx;
    struct xkb_keymap* xkb_km;
    struct xkb_state* xkb_st;

    int pending_w, pending_h;
    int frame_count;
    int saw_keymap;
    int saw_char_A;
    int saw_char_P_ru;
    int saw_ptr_btn;
    int saw_wheel;
    int saw_clip;
    int saw_deco_ssd;
    int saw_resize_800x600;
    int done;
};

static void commit_solid(struct App* app, int w, int h, uint32_t xrgb) {
    int stride = w * 4;
    size_t sz = (size_t)stride * (size_t)h;
    int fd = memfd_create("client-fb", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)sz) != 0) exit(2);
    uint32_t* px = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (px == MAP_FAILED) exit(3);
    for (int i = 0; i < w * h; ++i) px[i] = xrgb;
    munmap(px, sz);

    struct wl_shm_pool* pool = wl_shm_create_pool(app->shm, fd, (int32_t)sz);
    struct wl_buffer* buf = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
    // wlroots destroys the pool object before committing its buffers.
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(app->surface, buf, 0, 0);
    wl_surface_damage_buffer(app->surface, 0, 0, w, h);
    wl_surface_commit(app->surface);
    wl_display_flush(app->display);
}

static void on_wm_ping(void* data, struct wl_proxy* p, uint32_t serial) {
    (void)data;
    wl_proxy_marshal_flags(p, 3, NULL, wl_proxy_get_version(p), 0, serial);
}
static const struct { void (*ping)(void*, struct wl_proxy*, uint32_t); } wm_listener = {on_wm_ping};

static void on_xdg_surface_cfg(void* data, struct wl_proxy* p, uint32_t serial) {
    struct App* app = data;
    wl_proxy_marshal_flags(p, 4, NULL, wl_proxy_get_version(p), 0, serial);
    int w = app->pending_w > 0 ? app->pending_w : 640;
    int h = app->pending_h > 0 ? app->pending_h : 480;
    if (app->frame_count == 0) {
        commit_solid(app, w, h, 0x00112233u);
        app->frame_count = 1;
        fprintf(stderr, "[wl_client] committed frame 1: %dx%d 0x112233\n", w, h);
    } else if (w == 800 && h == 600) {
        app->saw_resize_800x600 = 1;
        commit_solid(app, w, h, 0x00445566u);
        app->frame_count = 2;
        fprintf(stderr, "[wl_client] committed frame 2 (resized): %dx%d 0x445566\n", w, h);
        app->done = 1;
    }
}
static const struct { void (*configure)(void*, struct wl_proxy*, uint32_t); } xdg_surf_listener = {on_xdg_surface_cfg};

static void on_tl_cfg(void* data, struct wl_proxy* p, int32_t w, int32_t h, struct wl_array* states) {
    (void)p; (void)states;
    struct App* app = data;
    app->pending_w = w;
    app->pending_h = h;
    fprintf(stderr, "[wl_client] toplevel configure: %dx%d\n", w, h);
}
static void on_tl_close(void* data, struct wl_proxy* p) {
    (void)p;
    ((struct App*)data)->done = 1;
}
static const struct {
    void (*configure)(void*, struct wl_proxy*, int32_t, int32_t, struct wl_array*);
    void (*close)(void*, struct wl_proxy*);
} tl_listener = {on_tl_cfg, on_tl_close};

static void on_deco_cfg(void* data, struct wl_proxy* p, uint32_t mode) {
    (void)p;
    if (mode == 2) ((struct App*)data)->saw_deco_ssd = 1;
}
static const struct { void (*configure)(void*, struct wl_proxy*, uint32_t); } deco_listener = {on_deco_cfg};

static void ptr_enter(void* d, struct wl_pointer* p, uint32_t s, struct wl_surface* sf, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)s; (void)sf; (void)x; (void)y;
}
static void ptr_leave(void* d, struct wl_pointer* p, uint32_t s, struct wl_surface* sf) {
    (void)d; (void)p; (void)s; (void)sf;
}
static void ptr_motion(void* d, struct wl_pointer* p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)t; (void)x; (void)y;
}
static void ptr_button(void* d, struct wl_pointer* p, uint32_t s, uint32_t t, uint32_t btn, uint32_t st) {
    (void)p; (void)s; (void)t;
    if (btn == 0x110 && st == 1) ((struct App*)d)->saw_ptr_btn = 1;
}
static void ptr_axis(void* d, struct wl_pointer* p, uint32_t t, uint32_t axis, wl_fixed_t val) {
    (void)p; (void)t; (void)axis; (void)val;
    struct App* app = d;
    if (!app->saw_wheel) commit_solid(app, 640, 480, 0x008899AAu);
    app->saw_wheel = 1;
}
static void ptr_frame(void* d, struct wl_pointer* p) { (void)d; (void)p; }
static void ptr_axis_src(void* d, struct wl_pointer* p, uint32_t src) { (void)d; (void)p; (void)src; }
static void ptr_axis_stop(void* d, struct wl_pointer* p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_disc(void* d, struct wl_pointer* p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = {
    ptr_enter, ptr_leave, ptr_motion, ptr_button, ptr_axis, ptr_frame, ptr_axis_src, ptr_axis_stop, ptr_axis_disc
};

static void kbd_keymap(void* d, struct wl_keyboard* k, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)k;
    struct App* app = d;
    if (fmt == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        char* map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            app->xkb_km = xkb_keymap_new_from_string(app->xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
            if (app->xkb_km) {
                app->xkb_st = xkb_state_new(app->xkb_km);
                app->saw_keymap = 1;
                fprintf(stderr, "[wl_client] xkb_keymap compiled OK (%u bytes)\n", size);
            }
            munmap(map, size);
        }
    }
    close(fd);
}
static void kbd_enter(void* d, struct wl_keyboard* k, uint32_t s, struct wl_surface* sf, struct wl_array* keys) {
    (void)d; (void)k; (void)s; (void)sf; (void)keys;
}
static void kbd_leave(void* d, struct wl_keyboard* k, uint32_t s, struct wl_surface* sf) {
    (void)d; (void)k; (void)s; (void)sf;
}
static void kbd_key(void* d, struct wl_keyboard* k, uint32_t s, uint32_t t, uint32_t key, uint32_t state) {
    (void)k; (void)s; (void)t;
    struct App* app = d;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED && app->xkb_st) {
        uint32_t cp = xkb_state_key_get_utf32(app->xkb_st, key + 8);
        fprintf(stderr, "[wl_client] key=%u -> U+%04X\n", key, cp);
        if (cp == 'A') app->saw_char_A = 1;
        if (cp == 0x041Fu) app->saw_char_P_ru = 1;  // Cyrillic 'П'
    }
}
static void kbd_mods(void* d, struct wl_keyboard* k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t grp) {
    (void)k; (void)s;
    struct App* app = d;
    if (app->xkb_st) {
        xkb_state_update_mask(app->xkb_st, dep, lat, lck, 0, 0, grp);
    }
}
static void kbd_repeat(void* d, struct wl_keyboard* k, int32_t r, int32_t del) { (void)d; (void)k; (void)r; (void)del; }
static const struct wl_keyboard_listener kbd_listener = {
    kbd_keymap, kbd_enter, kbd_leave, kbd_key, kbd_mods, kbd_repeat
};

static void offer_offer(void* d, struct wl_data_offer* o, const char* mime) { (void)d; (void)o; (void)mime; }
static const struct wl_data_offer_listener offer_listener = {offer_offer};

static void dd_offer(void* d, struct wl_data_device* dd, struct wl_data_offer* offer) {
    (void)dd;
    wl_data_offer_add_listener(offer, &offer_listener, d);
}
static void dd_enter(void* d, struct wl_data_device* dd, uint32_t s, struct wl_surface* sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer* o) {
    (void)d; (void)dd; (void)s; (void)sf; (void)x; (void)y; (void)o;
}
static void dd_leave(void* d, struct wl_data_device* dd) { (void)d; (void)dd; }
static void dd_motion(void* d, struct wl_data_device* dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)dd; (void)t; (void)x; (void)y; }
static void dd_drop(void* d, struct wl_data_device* dd) { (void)d; (void)dd; }
static void dd_sel(void* d, struct wl_data_device* dd, struct wl_data_offer* offer) {
    (void)dd;
    struct App* app = d;
    if (!offer) return;
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) return;
    wl_data_offer_receive(offer, "text/plain;charset=utf-8", pfd[1]);
    close(pfd[1]);
    wl_display_flush(app->display);
    char buf[256] = {};
    ssize_t n = read(pfd[0], buf, sizeof(buf) - 1);
    close(pfd[0]);
    if (n > 0) {
        fprintf(stderr, "[wl_client] clipboard received: '%s'\n", buf);
        if (strcmp(buf, "clip_hello\nworld") == 0) app->saw_clip = 1;
    }
    wl_data_offer_destroy(offer);
}
static const struct wl_data_device_listener dd_listener = {dd_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_sel};

static void reg_global(void* data, struct wl_registry* reg, uint32_t name, const char* iface, uint32_t ver) {
    (void)ver;
    struct App* app = data;
    if (strcmp(iface, "wl_compositor") == 0) {
        app->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    } else if (strcmp(iface, "wl_shm") == 0) {
        app->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, "xdg_wm_base") == 0) {
        app->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 3);
        wl_proxy_add_listener(app->wm_base, (void (**)(void))&wm_listener, app);
    } else if (strcmp(iface, "wl_seat") == 0) {
        app->seat = wl_registry_bind(reg, name, &wl_seat_interface, 5);
    } else if (strcmp(iface, "wl_data_device_manager") == 0) {
        app->ddm = wl_registry_bind(reg, name, &wl_data_device_manager_interface, 3);
    } else if (strcmp(iface, "zxdg_decoration_manager_v1") == 0) {
        app->deco_mgr = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    }
}
static void reg_remove(void* data, struct wl_registry* reg, uint32_t name) { (void)data; (void)reg; (void)name; }
static const struct wl_registry_listener reg_listener = {reg_global, reg_remove};

int main(void) {
    struct App app = {0};
    app.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_DEFAULT_INCLUDES);
    if (!app.xkb_ctx) {
        fprintf(stderr, "[wl_client] xkb_context_new failed\n");
        return 1;
    }
    app.display = wl_display_connect(NULL);
    if (!app.display) {
        fprintf(stderr, "[wl_client] wl_display_connect failed\n");
        return 1;
    }
    struct wl_registry* reg = wl_display_get_registry(app.display);
    wl_registry_add_listener(reg, &reg_listener, &app);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.shm || !app.wm_base || !app.seat || !app.ddm || !app.deco_mgr) {
        fprintf(stderr, "[wl_client] missing required globals\n");
        return 2;
    }

    app.pointer = wl_seat_get_pointer(app.seat);
    wl_pointer_add_listener(app.pointer, &ptr_listener, &app);
    app.keyboard = wl_seat_get_keyboard(app.seat);
    wl_keyboard_add_listener(app.keyboard, &kbd_listener, &app);
    app.data_dev = wl_data_device_manager_get_data_device(app.ddm, app.seat);
    wl_data_device_add_listener(app.data_dev, &dd_listener, &app);

    app.surface = wl_compositor_create_surface(app.compositor);
    app.xdg_surface = wl_proxy_marshal_flags(app.wm_base, 2, &xdg_surface_interface,
                                             wl_proxy_get_version(app.wm_base), 0, NULL, app.surface);
    wl_proxy_add_listener(app.xdg_surface, (void (**)(void))&xdg_surf_listener, &app);

    app.toplevel = wl_proxy_marshal_flags(app.xdg_surface, 1, &xdg_toplevel_interface,
                                          wl_proxy_get_version(app.xdg_surface), 0, NULL);
    wl_proxy_add_listener(app.toplevel, (void (**)(void))&tl_listener, &app);

    struct wl_proxy* deco = wl_proxy_marshal_flags(app.deco_mgr, 1, &zxdg_toplevel_decoration_v1_interface,
                                                   wl_proxy_get_version(app.deco_mgr), 0, NULL, app.toplevel);
    wl_proxy_add_listener(deco, (void (**)(void))&deco_listener, &app);

    wl_surface_commit(app.surface);

    while (!app.done && wl_display_dispatch(app.display) != -1) {
    }
    // Wait briefly so mock_link finishes reading frame 2.
    usleep(300000);
    wl_display_disconnect(app.display);

    if (!app.saw_keymap || !app.saw_char_A || !app.saw_char_P_ru ||
        !app.saw_ptr_btn || !app.saw_wheel || !app.saw_clip ||
        !app.saw_deco_ssd || !app.saw_resize_800x600) {
        fprintf(stderr,
                "[wl_client] FAIL keymap=%d A=%d P_ru=%d btn=%d wheel=%d clip=%d ssd=%d resize=%d\n",
                app.saw_keymap, app.saw_char_A, app.saw_char_P_ru,
                app.saw_ptr_btn, app.saw_wheel, app.saw_clip,
                app.saw_deco_ssd, app.saw_resize_800x600);
        return 3;
    }
    printf("WL_CLIENT_PASS\n");
    return 0;
}
