#include "wl_server.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

#include "wl_wire.hpp"
#include "xkb_keymap.hpp"

namespace plx_disp {

namespace {

constexpr uint32_t kGlobalCompositor = 1;
constexpr uint32_t kGlobalShm = 2;
constexpr uint32_t kGlobalXdgWmBase = 3;
constexpr uint32_t kGlobalOutput = 4;
constexpr uint32_t kGlobalSeat = 5;
constexpr uint32_t kGlobalDataDeviceMgr = 6;
constexpr uint32_t kGlobalDecorationMgr = 7;
constexpr uint32_t kGlobalRelPtrMgr = 8;
constexpr uint32_t kGlobalPtrConstraints = 9;
constexpr uint32_t kGlobalIdleInhibitMgr = 10;

constexpr uint32_t kWlShmFmtArgb8888 = 0;
constexpr uint32_t kWlShmFmtXrgb8888 = 1;
constexpr uint32_t kWlSeatCapPointer = 1;
constexpr uint32_t kWlSeatCapKeyboard = 2;

void erase_id(std::vector<uint32_t>& vec, uint32_t id) {
    vec.erase(std::remove(vec.begin(), vec.end(), id), vec.end());
}

bool is_text_mime(const std::string& mime) {
    return mime == "text/plain;charset=utf-8" || mime == "text/plain" || mime == "UTF8_STRING" || mime == "STRING";
}

uint32_t mod_bit_for_evdev(int evdev) {
    switch (evdev) {
        case KEY_LEFTSHIFT:
        case KEY_RIGHTSHIFT: return 1u;
        case KEY_CAPSLOCK: return 2u;
        case KEY_LEFTCTRL:
        case KEY_RIGHTCTRL: return 4u;
        case KEY_LEFTALT:
        case KEY_RIGHTALT: return 8u;
        case KEY_LEFTMETA:
        case KEY_RIGHTMETA: return 64u;
        default: return 0u;
    }
}

uint64_t now_us() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000ull + static_cast<uint64_t>(ts.tv_nsec) / 1000ull;
}

}  // namespace

WlServer::ShmPool::~ShmPool() {
    if (data) munmap(data, size);
    if (fd >= 0) close(fd);
}

uint32_t WlServer::now_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint32_t>(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
}

WlServer::WlServer(LinkServer& link, int width, int height, int dpi, double scale)
    : link_(link), scale_(scale), width_(width > 0 ? width : 1280), height_(height > 0 ? height : 720), dpi_(dpi > 0 ? dpi : 160) {}

WlServer::~WlServer() {
    stop();
}

bool WlServer::start(const std::string& socket_path) {
    sock_path_ = socket_path;
    unlink(sock_path_.c_str());

    // Prepare immutable memfd holding canonical us,ru XKB keymap.
    keymap_fd_ = create_memfd("plx-keymap", kXkbKeymapUsRuSize);
    if (keymap_fd_ < 0) {
        perror("[host] keymap memfd");
        return false;
    }
    size_t written = 0;
    while (written < kXkbKeymapUsRuSize) {
        ssize_t n = write(keymap_fd_, kXkbKeymapUsRu + written, kXkbKeymapUsRuSize - written);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            perror("[host] keymap write");
            return false;
        }
        written += static_cast<size_t>(n);
    }

    listen_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        perror("[host] wayland socket");
        return false;
    }
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (sock_path_.size() >= sizeof(addr.sun_path)) {
        fprintf(stderr, "[host] wayland socket path too long: %s\n", sock_path_.c_str());
        return false;
    }
    memcpy(addr.sun_path, sock_path_.c_str(), sock_path_.size() + 1);
    if (bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        perror("[host] wayland bind");
        return false;
    }
    chmod(sock_path_.c_str(), 0666);
    if (listen(listen_fd_, 16) != 0) {
        perror("[host] wayland listen");
        return false;
    }
    fprintf(stderr, "[host] Wayland compositor listening on %s (%dx%d @ %ddpi)\n",
            sock_path_.c_str(), width_, height_, dpi_);
    return true;
}

void WlServer::stop() {
    while (!clients_.empty()) {
        destroy_client(clients_.size() - 1);
    }
    if (listen_fd_ >= 0) {
        close(listen_fd_);
        listen_fd_ = -1;
    }
    if (!sock_path_.empty()) {
        unlink(sock_path_.c_str());
        sock_path_.clear();
    }
    if (keymap_fd_ >= 0) {
        close(keymap_fd_);
        keymap_fd_ = -1;
    }
}

void WlServer::accept_client() {
    for (;;) {
        int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            break;
        }
        auto* c = new Client();
        c->fd = fd;
        c->objs[1] = {ObjKind::Display, 0, 1};
        clients_.push_back(c);
        fprintf(stderr, "[host] Wayland client connected (fd=%d)\n", fd);
    }
}

void WlServer::destroy_client(size_t idx) {
    Client* c = clients_[idx];
    if (c->clip_pipe.fd >= 0) close(c->clip_pipe.fd);
    for (int fd : c->in_fds) close(fd);
    if (c->fd >= 0) close(c->fd);
    delete c;
    clients_.erase(clients_.begin() + static_cast<ptrdiff_t>(idx));
    update_idle_inhibit();
}

void WlServer::fill_poll_fds(std::vector<int>& fds) const {
    if (listen_fd_ >= 0) fds.push_back(listen_fd_);
    for (const Client* c : clients_) {
        if (c->fd >= 0) fds.push_back(c->fd);
        if (c->clip_pipe.fd >= 0) fds.push_back(c->clip_pipe.fd);
    }
}

bool WlServer::handle_fd(int fd) {
    if (fd == listen_fd_) {
        accept_client();
        return true;
    }
    for (size_t i = 0; i < clients_.size(); ++i) {
        Client* c = clients_[i];
        if (c->clip_pipe.fd == fd) {
            char buf[4096];
            for (;;) {
                ssize_t n = read(fd, buf, sizeof(buf));
                if (n > 0) {
                    if (c->clip_pipe.data.size() < 100000) {
                        c->clip_pipe.data.append(buf, static_cast<size_t>(n));
                    }
                } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                    close(c->clip_pipe.fd);
                    c->clip_pipe.fd = -1;
                    if (!c->clip_pipe.data.empty()) {
                        android_clip_ = c->clip_pipe.data;
                        link_.send_clipboard(c->clip_pipe.data);
                    }
                    c->clip_pipe.data.clear();
                    break;
                } else {
                    break;
                }
            }
            return true;
        }
        if (c->fd == fd) {
            uint8_t buf[16384];
            // Yield to input, signals and frame callbacks under continuous load.
            for (int batch = 0; batch < 4 && !c->dead; ++batch) {
                ssize_t n = recv_with_fds(fd, buf, sizeof(buf), c->in_fds);
                if (n > 0) {
                    c->in_buf.insert(c->in_buf.end(), buf, buf + n);
                    size_t consumed = 0;
                    while (c->in_buf.size() - consumed >= 8) {
                        const auto* message = c->in_buf.data() + consumed;
                        uint32_t obj_id = 0;
                        uint16_t opcode = 0, msg_size = 0;
                        memcpy(&obj_id, message, 4);
                        memcpy(&opcode, message + 4, 2);
                        memcpy(&msg_size, message + 6, 2);
                        if (msg_size < 8) {
                            c->dead = true;
                            break;
                        }
                        if (c->in_buf.size() - consumed < msg_size) break;
                        dispatch_request(*c, obj_id, opcode, message + 8, msg_size - 8);
                        consumed += msg_size;
                        if (c->dead) break;
                    }
                    c->in_buf.erase(c->in_buf.begin(), c->in_buf.begin() + consumed);
                } else if (n == 0) {
                    c->dead = true;
                    break;
                } else if (errno == EINTR) {
                    continue;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else {
                    c->dead = true;
                    break;
                }
            }
            if (c->dead) {
                fprintf(stderr, "[host] Wayland client disconnected (fd=%d)\n", c->fd);
                destroy_client(i);
            }
            return true;
        }
    }
    return false;
}

void WlServer::send_msg(Client& c, WlMsgOut& m) {
    if (c.dead || c.fd < 0) return;
    m.finalize();
    if (!send_msg_blocking_retry(c.fd, m.buf.data(), m.buf.size(), m.fds)) {
        c.dead = true;
    }
}

void WlServer::send_error(Client& c, uint32_t obj_id, uint32_t code, const char* msg) {
    WlMsgOut m(1, 0);  // wl_display.error
    m.u32(obj_id);
    m.u32(code);
    m.str(msg);
    send_msg(c, m);
    c.dead = true;
}

void WlServer::send_delete_id(Client& c, uint32_t obj_id) {
    if (obj_id >= 0xFF000000u) return;  // Server-allocated IDs don't emit delete_id.
    WlMsgOut m(1, 1);  // wl_display.delete_id
    m.u32(obj_id);
    send_msg(c, m);
}

void WlServer::send_output_info(Client& c, uint32_t output_id) {
    int pw_mm = (dpi_ > 0) ? (width_ * 254 / (dpi_ * 10)) : 200;
    int ph_mm = (dpi_ > 0) ? (height_ * 254 / (dpi_ * 10)) : 120;
    if (pw_mm <= 0) pw_mm = 100;
    if (ph_mm <= 0) ph_mm = 60;

    WlMsgOut geom(output_id, 0);  // wl_output.geometry
    geom.i32(0);
    geom.i32(0);
    geom.i32(pw_mm);
    geom.i32(ph_mm);
    geom.i32(0);  // unknown subpixel
    geom.str("PocketLinux");
    geom.str("Android Display");
    geom.i32(0);  // normal transform
    send_msg(c, geom);

    WlMsgOut mode(output_id, 1);  // wl_output.mode
    mode.u32(3);  // WL_OUTPUT_MODE_CURRENT | PREFERRED
    mode.i32(width_);
    mode.i32(height_);
    mode.i32(60000);
    send_msg(c, mode);

    WlMsgOut scale(output_id, 3);  // wl_output.scale
    scale.i32(1);
    send_msg(c, scale);

    WlMsgOut done(output_id, 2);  // wl_output.done
    send_msg(c, done);
}

void WlServer::send_keymap(Client& c, uint32_t kbd_id) {
    if (keymap_fd_ < 0) return;
    WlMsgOut km(kbd_id, 0);  // wl_keyboard.keymap
    km.u32(1);  // WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1
    km.fd(keymap_fd_);
    km.u32(static_cast<uint32_t>(kXkbKeymapUsRuSize));
    send_msg(c, km);

    WlMsgOut rep(kbd_id, 5);  // wl_keyboard.repeat_info
    rep.i32(25);
    rep.i32(400);
    send_msg(c, rep);
}

void WlServer::send_configure(Client& c, uint32_t surface_id) {
    auto it = c.surfaces.find(surface_id);
    if (it == c.surfaces.end() || !it->second.xdg_surface_id) return;
    Surface& s = it->second;
    if (s.xdg_toplevel_id) {
        WlMsgOut tc(s.xdg_toplevel_id, 0);  // xdg_toplevel.configure
        tc.i32(static_cast<int>(width_ / scale_ + 0.5));
        tc.i32(static_cast<int>(height_ / scale_ + 0.5));
        uint32_t states[2] = {1u /* MAXIMIZED */, 4u /* ACTIVATED */};
        tc.array(states, sizeof(states));
        send_msg(c, tc);
    }
    WlMsgOut sc(s.xdg_surface_id, 0);  // xdg_surface.configure
    sc.u32(next_serial());
    send_msg(c, sc);
    s.configured = true;
}

void WlServer::send_enter_if_needed(Client& c, uint32_t surface_id) {
    if (!surface_id) return;
    if (!c.pointer_entered && !c.pointer_ids.empty()) {
        for (uint32_t pid : c.pointer_ids) {
            WlMsgOut m(pid, 0);  // wl_pointer.enter
            m.u32(next_serial());
            m.u32(surface_id);
            m.fixed_double(pointer_x_ / scale_);
            m.fixed_double(pointer_y_ / scale_);
            send_msg(c, m);
            WlMsgOut fr(pid, 5);
            send_msg(c, fr);
        }
        c.pointer_entered = true;
    }
    if (!c.keyboard_entered && !c.keyboard_ids.empty()) {
        for (uint32_t kid : c.keyboard_ids) {
            WlMsgOut m(kid, 1);  // wl_keyboard.enter
            m.u32(next_serial());
            m.u32(surface_id);
            m.array(nullptr, 0);
            send_msg(c, m);
        }
        c.keyboard_entered = true;
    }
}

void WlServer::send_kbd_modifiers(Client& c, uint32_t kbd_id, uint32_t depressed, uint32_t group) {
    WlMsgOut m(kbd_id, 4);  // wl_keyboard.modifiers
    m.u32(next_serial());
    m.u32(depressed);
    m.u32(0);
    m.u32(0);
    m.u32(group);
    send_msg(c, m);
}

void WlServer::send_clipboard_offer(Client& c, uint32_t dd_id, const std::string& text) {
    uint32_t offer_id = c.next_server_id++;
    c.objs[offer_id] = {ObjKind::DataOffer, dd_id, 3};
    c.offer_text = text;

    WlMsgOut new_offer(dd_id, 0);  // wl_data_device.data_offer
    new_offer.u32(offer_id);
    send_msg(c, new_offer);

    WlMsgOut m1(offer_id, 0);  // wl_data_offer.offer
    m1.str("text/plain;charset=utf-8");
    send_msg(c, m1);

    WlMsgOut m2(offer_id, 0);
    m2.str("text/plain");
    send_msg(c, m2);

    WlMsgOut sel(dd_id, 5);  // wl_data_device.selection
    sel.u32(offer_id);
    send_msg(c, sel);
}

void WlServer::update_idle_inhibit() {
    bool active = false;
    for (const Client* c : clients_) {
        if (!c->idle_inhibitor_ids.empty()) {
            active = true;
            break;
        }
    }
    if (active != idle_inhibited_) {
        idle_inhibited_ = active;
        link_.send_stay_awake(active);
    }
}

void WlServer::blit_surface(Client& c, uint32_t surface_id, Surface& surf) {
    if (!surf.attached_buf) return;
    auto bit = c.buffers.find(surf.attached_buf);
    if (bit == c.buffers.end()) return;
    const Buffer& buf = bit->second;
    const ShmPool& pool = *buf.pool;

    // Labwc supplies separate cursor surfaces. Only a desktop toplevel
    // belongs in Link's framebuffer and can receive keyboard focus.
    if (!surf.xdg_toplevel_id) {
        WlMsgOut release(surf.attached_buf, 0);
        send_msg(c, release);
        surf.has_pending_buf = false;
        return;
    }

    if (buf.width <= 0 || buf.height <= 0 || buf.stride <= 0 || buf.offset < 0) return;
    size_t need_bytes = static_cast<size_t>(buf.offset) + static_cast<size_t>(buf.stride) * static_cast<size_t>(buf.height);
    if (need_bytes > pool.size) return;

    uint8_t* dst = link_.fb_ptr();
    int fb_w = link_.fb_width();
    int fb_h = link_.fb_height();
    int fb_stride = link_.fb_stride();
    if (!dst || fb_w <= 0 || fb_h <= 0) return;

    // Collect damage regions (default to full buffer if none specified or dimensions changed).
    std::vector<Rect> rects;
    if (!surf.presented || buf.width != surf.last_w || buf.height != surf.last_h ||
        (surf.pending_damage.empty() && surf.pending_buf_damage.empty())) {
        rects.push_back({0, 0, buf.width, buf.height});
    } else {
        // KWin sends damage in logical surface coordinates. Round outwards,
        // clipping before conversion (clients can invalidate up to INT_MAX).
        for (const Rect& r : surf.pending_damage) {
            if (r.w <= 0 || r.h <= 0) continue;
            auto edge = [&](double value, int limit, bool upper) {
                double px = std::clamp(value * scale_, 0.0, static_cast<double>(limit));
                return static_cast<int>(upper ? std::ceil(px) : std::floor(px));
            };
            int x = edge(r.x, fb_w, false), y = edge(r.y, fb_h, false);
            int right = edge(double(r.x) + r.w, fb_w, true);
            int bottom = edge(double(r.y) + r.h, fb_h, true);
            if (right > x && bottom > y) rects.push_back({x, y, right - x, bottom - y});
        }
        rects.insert(rects.end(), surf.pending_buf_damage.begin(), surf.pending_buf_damage.end());
    }
    surf.last_w = buf.width;
    surf.last_h = buf.height;

    const uint8_t* src_base = pool.data + buf.offset;
    for (const Rect& r : rects) {
        int x0 = std::max(0, r.x);
        int y0 = std::max(0, r.y);
        int x1 = std::min(r.x + r.w, std::min(buf.width, fb_w));
        int y1 = std::min(r.y + r.h, std::min(buf.height, fb_h));
        if (x1 <= x0 || y1 <= y0) continue;
        size_t row_bytes = static_cast<size_t>(x1 - x0) * 4;
        for (int y = y0; y < y1; ++y) {
            memcpy(dst + static_cast<size_t>(y) * fb_stride + static_cast<size_t>(x0) * 4,
                   src_base + static_cast<size_t>(y) * buf.stride + static_cast<size_t>(x0) * 4,
                   row_bytes);
        }
        if (!hidden_) link_.send_damage(x0, y0, x1 - x0, y1 - y0);
    }

    // Release buffer immediately after copy into memfd so client can reuse it right away.
    WlMsgOut rel(surf.attached_buf, 0);  // wl_buffer.release
    send_msg(c, rel);
    surf.has_pending_buf = false;

    if (!surf.presented) {
        surf.presented = true;
        // wlroots can create its nested output at 1280x720 before handling
        // the first configure. Repeat the requested size once after mapping.
        if (std::abs(buf.width - width_) > 1 || std::abs(buf.height - height_) > 1) send_configure(c, surface_id);
        c.active_toplevel_surface = surface_id;
        send_enter_if_needed(c, surface_id);
    }
    if (!first_frame_presented_) {
        fprintf(stderr, "[host] first Wayland frame %dx%d\n", buf.width, buf.height);
        first_frame_presented_ = true;
        link_.send_shell_ready();
    }
}

void WlServer::dispatch_request(Client& c, uint32_t obj_id, uint16_t opcode, const uint8_t* payload, size_t plen) {
    auto it = c.objs.find(obj_id);
    if (it == c.objs.end()) {
        // Ignore requests on recently destroyed objects if harmless, or return error.
        return;
    }
    Obj obj = it->second;
    WlMsgIn in{payload, plen, 0, &c.in_fds};

    switch (obj.kind) {
        case ObjKind::Display: {
            if (opcode == 0) {  // sync(new_id cb)
                uint32_t cb_id = 0;
                if (!in.read_u32(cb_id)) return;
                WlMsgOut done(cb_id, 0);
                done.u32(next_serial());
                send_msg(c, done);
                send_delete_id(c, cb_id);
            } else if (opcode == 1) {  // get_registry(new_id reg)
                uint32_t reg_id = 0;
                if (!in.read_u32(reg_id)) return;
                c.objs[reg_id] = {ObjKind::Registry, obj_id, 1};
                c.registry_ids.push_back(reg_id);
                struct Glob { uint32_t name; const char* iface; uint32_t ver; };
                const Glob globs[] = {
                    {kGlobalCompositor, "wl_compositor", 4},
                    {kGlobalShm, "wl_shm", 1},
                    {kGlobalXdgWmBase, "xdg_wm_base", 3},
                    {kGlobalOutput, "wl_output", 3},
                    {kGlobalSeat, "wl_seat", 7},
                    {kGlobalDataDeviceMgr, "wl_data_device_manager", 3},
                    {kGlobalDecorationMgr, "zxdg_decoration_manager_v1", 1},
                    {kGlobalRelPtrMgr, "zwp_relative_pointer_manager_v1", 1},
                    {kGlobalPtrConstraints, "zwp_pointer_constraints_v1", 1},
                    {kGlobalIdleInhibitMgr, "zwp_idle_inhibit_manager_v1", 1},
                };
                for (const auto& g : globs) {
                    WlMsgOut ev(reg_id, 0);  // wl_registry.global
                    ev.u32(g.name);
                    ev.str(g.iface);
                    ev.u32(g.ver);
                    send_msg(c, ev);
                }
            }
            break;
        }
        case ObjKind::Registry: {
            if (opcode == 0) {  // bind(name, iface, ver, new_id)
                uint32_t name = 0, ver = 0, new_id = 0;
                std::string iface;
                if (!in.read_u32(name) || !in.read_str(iface) || !in.read_u32(ver) || !in.read_u32(new_id)) return;
                if (name == kGlobalCompositor) {
                    c.objs[new_id] = {ObjKind::Compositor, 0, ver};
                } else if (name == kGlobalShm) {
                    c.objs[new_id] = {ObjKind::Shm, 0, ver};
                    WlMsgOut f1(new_id, 0); f1.u32(kWlShmFmtArgb8888); send_msg(c, f1);
                    WlMsgOut f2(new_id, 0); f2.u32(kWlShmFmtXrgb8888); send_msg(c, f2);
                } else if (name == kGlobalXdgWmBase) {
                    c.objs[new_id] = {ObjKind::XdgWmBase, 0, ver};
                } else if (name == kGlobalOutput) {
                    c.objs[new_id] = {ObjKind::Output, 0, ver};
                    c.output_ids.push_back(new_id);
                    send_output_info(c, new_id);
                } else if (name == kGlobalSeat) {
                    c.objs[new_id] = {ObjKind::Seat, 0, ver};
                    WlMsgOut cap(new_id, 0);
                    cap.u32(kWlSeatCapPointer | kWlSeatCapKeyboard);
                    send_msg(c, cap);
                    if (ver >= 2) {
                        WlMsgOut nm(new_id, 1);
                        nm.str("seat0");
                        send_msg(c, nm);
                    }
                } else if (name == kGlobalDataDeviceMgr) {
                    c.objs[new_id] = {ObjKind::DataDeviceManager, 0, ver};
                } else if (name == kGlobalDecorationMgr) {
                    c.objs[new_id] = {ObjKind::DecorationManager, 0, ver};
                } else if (name == kGlobalRelPtrMgr) {
                    c.objs[new_id] = {ObjKind::RelativePointerManager, 0, ver};
                } else if (name == kGlobalPtrConstraints) {
                    c.objs[new_id] = {ObjKind::PointerConstraints, 0, ver};
                } else if (name == kGlobalIdleInhibitMgr) {
                    c.objs[new_id] = {ObjKind::IdleInhibitManager, 0, ver};
                }
            }
            break;
        }
        case ObjKind::Compositor: {
            uint32_t new_id = 0;
            if (!in.read_u32(new_id)) return;
            if (opcode == 0) {  // create_surface
                c.objs[new_id] = {ObjKind::Surface, 0, obj.version};
                c.surfaces[new_id] = Surface{};
            } else if (opcode == 1) {  // create_region
                c.objs[new_id] = {ObjKind::Region, 0, obj.version};
            }
            break;
        }
        case ObjKind::Region: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::Shm: {
            if (opcode == 0) {  // create_pool(new_id, fd, size)
                uint32_t pool_id = 0;
                int32_t size = 0;
                int fd = -1;
                if (!in.read_u32(pool_id) || !in.read_i32(size) || !in.read_fd(fd)) return;
                if (size <= 0) {
                    close(fd);
                    send_error(c, obj_id, 2, "invalid shm pool size");
                    return;
                }
                void* p = mmap(nullptr, static_cast<size_t>(size), PROT_READ, MAP_SHARED, fd, 0);
                if (p == MAP_FAILED) {
                    close(fd);
                    send_error(c, obj_id, 2, "shm mmap failed");
                    return;
                }
                c.objs[pool_id] = {ObjKind::ShmPool, 0, 1};
                c.pools[pool_id] = std::make_shared<ShmPool>(fd, static_cast<uint8_t*>(p), static_cast<size_t>(size));
            }
            break;
        }
        case ObjKind::ShmPool: {
            auto pit = c.pools.find(obj_id);
            if (pit == c.pools.end()) return;
            ShmPool& pool = *pit->second;
            if (opcode == 0) {  // create_buffer(id, off, w, h, stride, fmt)
                uint32_t buf_id = 0, fmt = 0;
                int32_t off = 0, w = 0, h = 0, stride = 0;
                if (!in.read_u32(buf_id) || !in.read_i32(off) || !in.read_i32(w) ||
                    !in.read_i32(h) || !in.read_i32(stride) || !in.read_u32(fmt)) return;
                if (off < 0 || w <= 0 || h <= 0 || stride <= 0 || w > stride / 4 ||
                    static_cast<uint64_t>(off) + static_cast<uint64_t>(stride) * h > pool.size) {
                    send_error(c, obj_id, 1, "invalid shm buffer dimensions");
                    return;
                }
                c.objs[buf_id] = {ObjKind::Buffer, obj_id, 1};
                c.buffers[buf_id] = {pit->second, off, w, h, stride, fmt};
            } else if (opcode == 1) {  // destroy
                c.pools.erase(pit);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 2) {  // resize(size)
                int32_t new_size = 0;
                if (!in.read_i32(new_size) || new_size <= 0 || static_cast<size_t>(new_size) <= pool.size) return;
                void* p = mmap(nullptr, static_cast<size_t>(new_size), PROT_READ, MAP_SHARED, pool.fd, 0);
                if (p == MAP_FAILED) {
                    send_error(c, obj_id, 2, "shm resize mmap failed");
                    return;
                }
                munmap(pool.data, pool.size);
                pool.data = static_cast<uint8_t*>(p);
                pool.size = static_cast<size_t>(new_size);
            }
            break;
        }
        case ObjKind::Buffer: {
            if (opcode == 0) {  // destroy
                c.buffers.erase(obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::Surface: {
            auto sit = c.surfaces.find(obj_id);
            if (opcode == 0) {  // destroy
                c.surfaces.erase(obj_id);
                c.objs.erase(obj_id);
                if (c.active_toplevel_surface == obj_id) c.active_toplevel_surface = 0;
                send_delete_id(c, obj_id);
            } else if (opcode == 1 && sit != c.surfaces.end()) {  // attach(buf, x, y)
                uint32_t buf_id = 0;
                int32_t x = 0, y = 0;
                if (!in.read_u32(buf_id) || !in.read_i32(x) || !in.read_i32(y)) return;
                sit->second.attached_buf = buf_id;
                sit->second.has_pending_buf = (buf_id != 0);
            } else if (opcode == 2 && sit != c.surfaces.end()) {  // damage
                Rect r{};
                if (in.read_i32(r.x) && in.read_i32(r.y) && in.read_i32(r.w) && in.read_i32(r.h)) {
                    sit->second.pending_damage.push_back(r);
                }
            } else if (opcode == 3 && sit != c.surfaces.end()) {  // frame(new_id cb)
                uint32_t cb_id = 0;
                if (in.read_u32(cb_id)) {
                    c.objs[cb_id] = {ObjKind::Callback, obj_id, 1};
                    sit->second.pending_frame_cbs.push_back(cb_id);
                }
            } else if (opcode == 6 && sit != c.surfaces.end()) {  // commit
                Surface& surf = sit->second;
                if (surf.xdg_surface_id && !surf.configured && !surf.has_pending_buf) {
                    for (uint32_t oid : c.output_ids) {
                        WlMsgOut en(obj_id, 0);  // wl_surface.enter
                        en.u32(oid);
                        send_msg(c, en);
                    }
                    send_configure(c, obj_id);
                } else if (surf.has_pending_buf) {
                    blit_surface(c, obj_id, surf);
                }
                surf.pending_damage.clear();
                surf.pending_buf_damage.clear();
                for (uint32_t cb : surf.pending_frame_cbs) {
                    surf.active_frame_cbs.push_back(cb);
                }
                surf.pending_frame_cbs.clear();
            } else if (opcode == 9 && sit != c.surfaces.end()) {  // damage_buffer
                Rect r{};
                if (in.read_i32(r.x) && in.read_i32(r.y) && in.read_i32(r.w) && in.read_i32(r.h)) {
                    sit->second.pending_buf_damage.push_back(r);
                }
            }
            break;
        }
        case ObjKind::XdgWmBase: {
            if (opcode == 0) {  // destroy
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1) {  // create_positioner
                uint32_t pid = 0;
                if (in.read_u32(pid)) c.objs[pid] = {ObjKind::Region, 0, 1};
            } else if (opcode == 2) {  // get_xdg_surface(new_id, wl_surface)
                uint32_t xdg_id = 0, surf_id = 0;
                if (!in.read_u32(xdg_id) || !in.read_u32(surf_id)) return;
                c.objs[xdg_id] = {ObjKind::XdgSurface, surf_id, obj.version};
                c.xdg_to_wl_surface[xdg_id] = surf_id;
                auto sit = c.surfaces.find(surf_id);
                if (sit != c.surfaces.end()) {
                    sit->second.xdg_surface_id = xdg_id;
                }
            }
            break;
        }
        case ObjKind::XdgSurface: {
            if (opcode == 0) {  // destroy
                auto it2 = c.xdg_to_wl_surface.find(obj_id);
                if (it2 != c.xdg_to_wl_surface.end()) {
                    auto sit = c.surfaces.find(it2->second);
                    if (sit != c.surfaces.end()) sit->second.xdg_surface_id = 0;
                    c.xdg_to_wl_surface.erase(it2);
                }
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1) {  // get_toplevel(new_id)
                uint32_t tl_id = 0;
                if (!in.read_u32(tl_id)) return;
                c.objs[tl_id] = {ObjKind::XdgToplevel, obj_id, obj.version};
                c.toplevel_to_xdg[tl_id] = obj_id;
                auto it2 = c.xdg_to_wl_surface.find(obj_id);
                if (it2 != c.xdg_to_wl_surface.end()) {
                    auto sit = c.surfaces.find(it2->second);
                    if (sit != c.surfaces.end()) {
                        sit->second.xdg_toplevel_id = tl_id;
                        c.active_toplevel_surface = it2->second;
                    }
                }
            } else if (opcode == 2) {  // get_popup(new_id, ...)
                uint32_t pop_id = 0;
                if (in.read_u32(pop_id)) c.objs[pop_id] = {ObjKind::XdgPopup, obj_id, obj.version};
            }
            break;
        }
        case ObjKind::XdgToplevel: {
            if (opcode == 0) {
                c.toplevel_to_xdg.erase(obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::XdgPopup: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::Output: {
            if (opcode == 0) {  // release
                erase_id(c.output_ids, obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::Seat: {
            if (opcode == 0) {  // get_pointer
                uint32_t pid = 0;
                if (!in.read_u32(pid)) return;
                c.objs[pid] = {ObjKind::Pointer, obj_id, obj.version};
                c.pointer_ids.push_back(pid);
                if (c.active_toplevel_surface) send_enter_if_needed(c, c.active_toplevel_surface);
            } else if (opcode == 1) {  // get_keyboard
                uint32_t kid = 0;
                if (!in.read_u32(kid)) return;
                c.objs[kid] = {ObjKind::Keyboard, obj_id, obj.version};
                c.keyboard_ids.push_back(kid);
                send_keymap(c, kid);
                if (c.active_toplevel_surface) send_enter_if_needed(c, c.active_toplevel_surface);
            } else if (opcode == 2) {  // get_touch
                uint32_t tid = 0;
                if (in.read_u32(tid)) c.objs[tid] = {ObjKind::Region, obj_id, obj.version};
            } else if (opcode == 3) {  // release
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::Pointer: {
            if (opcode == 0) {  // set_cursor(serial, surface, hx, hy)
                uint32_t ser = 0, surf = 0;
                int32_t hx = 0, hy = 0;
                if (in.read_u32(ser) && in.read_u32(surf) && in.read_i32(hx) && in.read_i32(hy)) {
                    link_.send_cursor_shape(surf == 0 ? 0 : 32512);
                }
            } else if (opcode == 1) {  // release
                erase_id(c.pointer_ids, obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::Keyboard: {
            if (opcode == 0) {  // release
                erase_id(c.keyboard_ids, obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::DataDeviceManager: {
            if (opcode == 0) {  // create_data_source(new_id)
                uint32_t sid = 0;
                if (!in.read_u32(sid)) return;
                c.objs[sid] = {ObjKind::DataSource, obj_id, obj.version};
                c.sources[sid] = DataSource{};
            } else if (opcode == 1) {  // get_data_device(new_id, seat)
                uint32_t ddid = 0;
                if (!in.read_u32(ddid)) return;
                c.objs[ddid] = {ObjKind::DataDevice, obj_id, obj.version};
                c.data_device_ids.push_back(ddid);
                if (!android_clip_.empty()) send_clipboard_offer(c, ddid, android_clip_);
            }
            break;
        }
        case ObjKind::DataSource: {
            auto sit = c.sources.find(obj_id);
            if (opcode == 0 && sit != c.sources.end()) {  // offer(mime)
                std::string mime;
                if (in.read_str(mime) && is_text_mime(mime)) {
                    if (!sit->second.has_text || mime == "text/plain;charset=utf-8") {
                        sit->second.has_text = true;
                        sit->second.mime = mime;
                    }
                }
            } else if (opcode == 1) {  // destroy
                c.sources.erase(obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::DataDevice: {
            if (opcode == 1) {  // set_selection(source, serial)
                uint32_t src_id = 0;
                if (!in.read_u32(src_id) || src_id == 0) return;
                auto sit = c.sources.find(src_id);
                if (sit != c.sources.end() && sit->second.has_text) {
                    int pfd[2];
                    if (pipe2(pfd, O_CLOEXEC | O_NONBLOCK) == 0) {
                        if (c.clip_pipe.fd >= 0) close(c.clip_pipe.fd);
                        c.clip_pipe.fd = pfd[0];
                        c.clip_pipe.data.clear();
                        WlMsgOut snd(src_id, 1);  // wl_data_source.send(mime, fd)
                        snd.str(sit->second.mime.c_str());
                        snd.fd(pfd[1]);
                        send_msg(c, snd);
                        close(pfd[1]);
                    }
                }
            } else if (opcode == 2) {  // release
                erase_id(c.data_device_ids, obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::DataOffer: {
            if (opcode == 1) {  // receive(mime, fd)
                std::string mime;
                int fd = -1;
                if (!in.read_str(mime) || !in.read_fd(fd)) return;
                size_t w = 0;
                while (w < c.offer_text.size()) {
                    ssize_t n = write(fd, c.offer_text.data() + w, c.offer_text.size() - w);
                    if (n <= 0) break;
                    w += static_cast<size_t>(n);
                }
                close(fd);
            } else if (opcode == 2) {  // destroy
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::DecorationManager: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1) {  // get_toplevel_decoration(new_id, toplevel)
                uint32_t did = 0, tl = 0;
                if (!in.read_u32(did) || !in.read_u32(tl)) return;
                c.objs[did] = {ObjKind::ToplevelDecoration, tl, 1};
                WlMsgOut cfg(did, 0);
                cfg.u32(2);  // ZZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                send_msg(c, cfg);
            }
            break;
        }
        case ObjKind::ToplevelDecoration: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1 || opcode == 2) {
                WlMsgOut cfg(obj_id, 0);
                cfg.u32(2);  // Enforce SERVER_SIDE so labwc fills output cleanly.
                send_msg(c, cfg);
            }
            break;
        }
        case ObjKind::RelativePointerManager: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1) {  // get_relative_pointer(new_id, ptr)
                uint32_t rpid = 0;
                if (!in.read_u32(rpid)) return;
                c.objs[rpid] = {ObjKind::RelativePointer, obj_id, 1};
                c.rel_pointer_ids.push_back(rpid);
            }
            break;
        }
        case ObjKind::RelativePointer: {
            if (opcode == 0) {
                erase_id(c.rel_pointer_ids, obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::PointerConstraints: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1 || opcode == 2) {
                uint32_t cid = 0;
                if (!in.read_u32(cid)) return;
                c.objs[cid] = {opcode == 1 ? ObjKind::LockedPointer : ObjKind::ConfinedPointer, obj_id, 1};
                link_.send_cursor_clip(0, 0, width_, height_);
                WlMsgOut ev(cid, 0);  // locked / confined
                send_msg(c, ev);
            }
            break;
        }
        case ObjKind::LockedPointer:
        case ObjKind::ConfinedPointer: {
            if (opcode == 0) {
                link_.send_cursor_clip(0, 0, 0, 0);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            }
            break;
        }
        case ObjKind::IdleInhibitManager: {
            if (opcode == 0) {
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
            } else if (opcode == 1) {  // create_inhibitor(new_id, surface)
                uint32_t iid = 0;
                if (!in.read_u32(iid)) return;
                c.objs[iid] = {ObjKind::IdleInhibitor, obj_id, 1};
                c.idle_inhibitor_ids.push_back(iid);
                update_idle_inhibit();
            }
            break;
        }
        case ObjKind::IdleInhibitor: {
            if (opcode == 0) {
                erase_id(c.idle_inhibitor_ids, obj_id);
                c.objs.erase(obj_id);
                send_delete_id(c, obj_id);
                update_idle_inhibit();
            }
            break;
        }
        default:
            break;
    }
}

void WlServer::on_resize(int w, int h) {
    // Android sends z 0 0 from onStop. Keep the Wayland output alive and
    // release buffers normally so the guest can keep working in the background.
    if (w == 0 && h == 0) {
        hidden_ = true;
        return;
    }
    if (w <= 0 || h <= 0) return;
    w = std::min(w, 4096);
    h = std::min(h, 4096);
    const bool restoring = hidden_;
    hidden_ = false;
    if ((w == width_ && h == height_) || !link_.ensure_fb(w, h)) {
        // Even a static final frame committed while hidden must become visible.
        if (restoring && first_frame_presented_) link_.send_damage(0, 0, width_, height_);
        return;
    }
    width_ = w;
    height_ = h;
    link_.send_fb_header();
    for (Client* c : clients_) {
        for (uint32_t oid : c->output_ids) {
            WlMsgOut mode(oid, 1);
            mode.u32(3);
            mode.i32(width_);
            mode.i32(height_);
            mode.i32(60000);
            send_msg(*c, mode);
            WlMsgOut done(oid, 2);
            send_msg(*c, done);
        }
        for (auto& kv : c->surfaces) {
            if (kv.second.xdg_toplevel_id) {
                // A new memfd has no prior pixels, even if the buffer size
                // has not caught up with the new configure yet.
                kv.second.last_w = 0;
                send_configure(*c, kv.first);
            }
        }
    }
}

void WlServer::on_pointer(int x, int y, int buttons, bool has_rel, int dx, int dy) {
    pointer_x_ = x;
    pointer_y_ = y;
    uint32_t t = now_ms();
    uint32_t b = static_cast<uint32_t>(buttons);
    uint32_t diff = b ^ last_buttons_;
    uint64_t tus = now_us();

    for (Client* c : clients_) {
        if (c->pointer_ids.empty()) continue;
        if (!c->pointer_entered && c->active_toplevel_surface) {
            send_enter_if_needed(*c, c->active_toplevel_surface);
        }
        for (uint32_t pid : c->pointer_ids) {
            WlMsgOut mot(pid, 2);  // wl_pointer.motion
            mot.u32(t);
            mot.fixed_double(x / scale_);
            mot.fixed_double(y / scale_);
            send_msg(*c, mot);

            if (has_rel) {
                for (uint32_t rpid : c->rel_pointer_ids) {
                    WlMsgOut rm(rpid, 0);  // relative_motion
                    rm.u32(static_cast<uint32_t>(tus >> 32));
                    rm.u32(static_cast<uint32_t>(tus & 0xFFFFFFFFu));
                    rm.fixed_double(dx / scale_);
                    rm.fixed_double(dy / scale_);
                    rm.fixed_double(dx / scale_);
                    rm.fixed_double(dy / scale_);
                    send_msg(*c, rm);
                }
            }

            const struct { uint32_t mask; uint32_t btn; } map[] = {
                {1u, 0x110u /* BTN_LEFT */},
                {2u, 0x111u /* BTN_RIGHT */},
                {4u, 0x112u /* BTN_MIDDLE */},
            };
            for (const auto& entry : map) {
                if (diff & entry.mask) {
                    WlMsgOut bt(pid, 3);  // wl_pointer.button
                    bt.u32(next_serial());
                    bt.u32(t);
                    bt.u32(entry.btn);
                    bt.u32((b & entry.mask) ? 1u : 0u);
                    send_msg(*c, bt);
                }
            }
            WlMsgOut fr(pid, 5);  // wl_pointer.frame
            send_msg(*c, fr);
        }
    }
    last_buttons_ = b;
}

void WlServer::on_wheel(bool vertical, int delta) {
    uint32_t t = now_ms();
    double val = vertical ? (-static_cast<double>(delta) * 15.0 / 120.0)
                          : (static_cast<double>(delta) * 15.0 / 120.0);
    for (Client* c : clients_) {
        for (uint32_t pid : c->pointer_ids) {
            WlMsgOut src(pid, 6);  // wl_pointer.axis_source(wheel)
            src.u32(0);
            send_msg(*c, src);
            WlMsgOut ax(pid, 4);  // wl_pointer.axis
            ax.u32(t);
            ax.u32(vertical ? 0u : 1u);
            ax.fixed_double(val);
            send_msg(*c, ax);
            WlMsgOut fr(pid, 5);
            send_msg(*c, fr);
        }
    }
}

void WlServer::on_key(int vk, bool down) {
    int evdev = vk_to_evdev(vk);
    if (evdev <= 0) return;
    uint32_t t = now_ms();
    uint32_t mbit = mod_bit_for_evdev(evdev);
    if (mbit) {
        if (down) mods_depressed_ |= mbit;
        else mods_depressed_ &= ~mbit;
    }
    for (Client* c : clients_) {
        if (!c->keyboard_entered && c->active_toplevel_surface) {
            send_enter_if_needed(*c, c->active_toplevel_surface);
        }
        for (uint32_t kid : c->keyboard_ids) {
            WlMsgOut k(kid, 3);  // wl_keyboard.key
            k.u32(next_serial());
            k.u32(t);
            k.u32(static_cast<uint32_t>(evdev));
            k.u32(down ? 1u : 0u);
            send_msg(*c, k);
            if (mbit) send_kbd_modifiers(*c, kid, mods_depressed_, 0);
        }
    }
}

void WlServer::on_text(const std::string& utf8) {
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    uint32_t t = now_ms();
    while (p < end) {
        uint32_t cp = decode_utf8(p, end);
        KeyAction act{};
        if (!codepoint_to_key_action(cp, act)) continue;
        uint32_t tmp_mods = mods_depressed_ | (act.shift ? 1u : 0u);
        for (Client* c : clients_) {
            if (!c->keyboard_entered && c->active_toplevel_surface) {
                send_enter_if_needed(*c, c->active_toplevel_surface);
            }
            for (uint32_t kid : c->keyboard_ids) {
                send_kbd_modifiers(*c, kid, tmp_mods, static_cast<uint32_t>(act.group));
                WlMsgOut kd(kid, 3);
                kd.u32(next_serial());
                kd.u32(t);
                kd.u32(static_cast<uint32_t>(act.evdev));
                kd.u32(1u);
                send_msg(*c, kd);
                WlMsgOut ku(kid, 3);
                ku.u32(next_serial());
                ku.u32(t);
                ku.u32(static_cast<uint32_t>(act.evdev));
                ku.u32(0u);
                send_msg(*c, ku);
                send_kbd_modifiers(*c, kid, mods_depressed_, 0);
            }
        }
    }
}

void WlServer::on_focus() {
    for (Client* c : clients_) {
        c->pointer_entered = false;
        c->keyboard_entered = false;
        if (c->active_toplevel_surface) {
            send_enter_if_needed(*c, c->active_toplevel_surface);
        }
    }
}

void WlServer::on_android_clipboard(const std::string& text) {
    android_clip_ = text;
    for (Client* c : clients_) {
        for (uint32_t ddid : c->data_device_ids) {
            send_clipboard_offer(*c, ddid, text);
        }
    }
}

int WlServer::tick_frames() {
    bool any_pending = false;
    for (const Client* c : clients_) {
        for (const auto& kv : c->surfaces) {
            if (!kv.second.active_frame_cbs.empty()) {
                any_pending = true;
                break;
            }
        }
        if (any_pending) break;
    }
    if (!any_pending) return -1;
    uint32_t now = now_ms();
    uint32_t elapsed = now - last_frame_ms_;
    const uint32_t interval = hidden_ ? 250 : 16;
    if (elapsed < interval) return static_cast<int>(interval - elapsed);
    last_frame_ms_ = now;
    for (Client* c : clients_) {
        for (auto& kv : c->surfaces) {
            if (kv.second.active_frame_cbs.empty()) continue;
            for (uint32_t cb : kv.second.active_frame_cbs) {
                WlMsgOut done(cb, 0);
                done.u32(now);
                send_msg(*c, done);
                c->objs.erase(cb);
                send_delete_id(*c, cb);
            }
            kv.second.active_frame_cbs.clear();
        }
    }
    return -1;
}

}  // namespace plx_disp
