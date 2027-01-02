#pragma once

#include <stdint.h>

#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "link_server.hpp"

namespace plx_disp {

class WlServer {
public:
    WlServer(LinkServer& link, int width, int height, int dpi, double scale = 1.0);
    ~WlServer();

    bool start(const std::string& socket_path);
    void stop();

    int listen_fd() const { return listen_fd_; }
    void accept_client();

    void fill_poll_fds(std::vector<int>& fds) const;
    bool handle_fd(int fd);

    void on_resize(int w, int h, double scale);
    void on_pointer(int x, int y, int buttons, bool has_rel, int dx, int dy);
    void on_wheel(bool vertical, int delta);
    void on_key(int vk, bool down);
    void on_text(const std::string& utf8);
    void on_focus();
    void on_android_clipboard(const std::string& text);

    // Pace pending frame callbacks. Return the next poll timeout in ms (-1 if idle).
    int tick_frames();

private:
    enum class ObjKind {
        Display,
        Registry,
        Callback,
        Compositor,
        Region,
        Shm,
        ShmPool,
        Buffer,
        Surface,
        XdgWmBase,
        XdgSurface,
        XdgToplevel,
        XdgPopup,
        Output,
        Seat,
        Pointer,
        Keyboard,
        DataDeviceManager,
        DataDevice,
        DataSource,
        DataOffer,
        DecorationManager,
        ToplevelDecoration,
        RelativePointerManager,
        RelativePointer,
        PointerConstraints,
        LockedPointer,
        ConfinedPointer,
        IdleInhibitManager,
        IdleInhibitor,
    };

    struct Obj {
        ObjKind kind;
        uint32_t parent_id = 0;  // e.g., pool_id for Buffer, surface_id for XdgSurface
        uint32_t version = 1;
    };

    struct ShmPool {
        ShmPool(int fd, uint8_t* data, size_t size) : fd(fd), data(data), size(size) {}
        ~ShmPool();
        ShmPool(const ShmPool&) = delete;
        ShmPool& operator=(const ShmPool&) = delete;
        int fd = -1;
        uint8_t* data = nullptr;
        size_t size = 0;
    };

    struct Buffer {
        // A wl_buffer remains valid after wl_shm_pool.destroy, even if the
        // client reuses the pool's protocol ID for a different object.
        std::shared_ptr<ShmPool> pool;
        int32_t offset = 0;
        int32_t width = 0;
        int32_t height = 0;
        int32_t stride = 0;
        uint32_t format = 0;
    };

    struct Rect {
        int32_t x, y, w, h;
    };

    struct Surface {
        uint32_t attached_buf = 0;
        bool has_pending_buf = false;
        std::vector<Rect> pending_damage;
        std::vector<Rect> pending_buf_damage;
        std::vector<uint32_t> pending_frame_cbs;
        std::vector<uint32_t> active_frame_cbs;
        uint32_t xdg_surface_id = 0;
        uint32_t xdg_toplevel_id = 0;
        bool configured = false;
        bool presented = false;
        int32_t last_w = 0;
        int32_t last_h = 0;
    };

    struct DataSource {
        bool has_text = false;
        std::string mime;
    };

    struct ClipPipe {
        int fd = -1;
        std::string data;
    };

    struct Client {
        int fd = -1;
        std::vector<uint8_t> in_buf;
        std::deque<int> in_fds;
        std::unordered_map<uint32_t, Obj> objs;
        std::unordered_map<uint32_t, std::shared_ptr<ShmPool>> pools;
        std::unordered_map<uint32_t, Buffer> buffers;
        std::unordered_map<uint32_t, Surface> surfaces;
        std::unordered_map<uint32_t, DataSource> sources;
        std::unordered_map<uint32_t, uint32_t> xdg_to_wl_surface;
        std::unordered_map<uint32_t, uint32_t> toplevel_to_xdg;
        std::vector<uint32_t> registry_ids;
        std::vector<uint32_t> output_ids;
        std::vector<uint32_t> pointer_ids;
        std::vector<uint32_t> keyboard_ids;
        std::vector<uint32_t> data_device_ids;
        std::vector<uint32_t> rel_pointer_ids;
        std::vector<uint32_t> idle_inhibitor_ids;
        uint32_t active_toplevel_surface = 0;
        uint32_t next_server_id = 0xFF000000u;
        bool pointer_entered = false;
        bool keyboard_entered = false;
        std::string offer_text;
        ClipPipe clip_pipe;
        bool dead = false;
    };

    void destroy_client(size_t idx);
    void dispatch_request(Client& c, uint32_t obj_id, uint16_t opcode, const uint8_t* payload, size_t plen);
    void send_msg(Client& c, struct WlMsgOut& m);
    void send_error(Client& c, uint32_t obj_id, uint32_t code, const char* msg);
    void send_delete_id(Client& c, uint32_t obj_id);
    void send_output_info(Client& c, uint32_t output_id);
    void send_keymap(Client& c, uint32_t kbd_id);
    void send_configure(Client& c, uint32_t surface_id);
    void send_enter_if_needed(Client& c, uint32_t surface_id);
    void send_kbd_modifiers(Client& c, uint32_t kbd_id, uint32_t depressed, uint32_t group);
    void send_clipboard_offer(Client& c, uint32_t dd_id, const std::string& text);
    void update_idle_inhibit();
    void blit_surface(Client& c, uint32_t surface_id, Surface& surf);

    uint32_t next_serial() { return ++serial_; }
    static uint32_t now_ms();

    LinkServer& link_;
    std::string sock_path_;
    int listen_fd_ = -1;
    // Android pixels per logical unit of KWin's nested output.
    double scale_;
    int width_ = 1280;
    int height_ = 720;
    int dpi_ = 160;
    int keymap_fd_ = -1;
    uint32_t serial_ = 1;
    uint32_t last_buttons_ = 0;
    uint32_t mods_depressed_ = 0;
    int pointer_x_ = 0;
    int pointer_y_ = 0;
    uint32_t last_frame_ms_ = 0;
    bool first_frame_presented_ = false;
    bool hidden_ = false;
    bool idle_inhibited_ = false;
    std::string android_clip_;
    std::vector<Client*> clients_;
};

}  // namespace plx_disp
