#pragma once

#include <stdint.h>

#include "damage.hpp"

#include <functional>
#include <string>
#include <vector>

namespace plx_disp {

struct LinkCallbacks {
    std::function<void(int w, int h, int units)> on_resize;
    std::function<void(int x, int y, int buttons, bool has_rel, int dx, int dy)> on_pointer;
    std::function<void(bool vertical, int delta)> on_wheel;
    std::function<void(int vk, bool down)> on_key;
    std::function<void(const std::string& utf8)> on_text;
    std::function<void(const std::string& text)> on_clipboard;
    std::function<void()> on_focus;
    std::function<void(const std::string& cmd)> on_spawn;
    std::function<void(const std::string& dns_csv)> on_dns;
    std::function<void(bool recording)> on_sound_wake;
    std::function<void()> on_vulkan_wake;
    std::function<void()> on_virgl_wake;
};

class LinkServer {
public:
    LinkServer();
    ~LinkServer();

    bool start(const std::string& abstract_name, const std::string& control_sock_path,
               int init_w, int init_h, LinkCallbacks cb);
    void stop();

    int listen_fd() const { return listen_fd_; }
    int client_fd() const { return client_fd_; }
    int control_listen_fd() const { return ctrl_listen_fd_; }
    const std::vector<int>& control_clients() const { return ctrl_clients_; }

    void accept_client();
    void handle_client_io();
    int create_input_channel();
    void accept_control_client();
    void handle_control_io(int fd);

    bool ensure_fb(int w, int h);
    uint8_t* fb_ptr() const { return fb_ptr_; }
    int fb_width() const { return fb_w_; }
    int fb_height() const { return fb_h_; }
    int fb_stride() const { return fb_stride_; }

    void send_fb_header();
    void send_damage(const Damage& damage);
    void send_snapshot();
    void send_shell_ready();
    void send_cursor_shape(int idc);
    void send_cursor_clip(int l, int t, int r, int b);
    void send_stay_awake(bool on);
    void send_recording();
    void send_clipboard(const std::string& text);
    void send_hand_over(const std::string& verb, const std::string& what);
    void send_ended(bool restart);

private:
    void close_client();
    void send_line(const std::string& line);
    void process_line(const std::string& line);
    void process_control_line(int fd, const std::string& line);
    void free_fb();

    int listen_fd_ = -1;
    int client_fd_ = -1;
    int ctrl_listen_fd_ = -1;
    int editor_fd_ = -1;
    int input_fd_ = -1;
    uint32_t input_generation_ = 0;
    std::string ctrl_path_;
    std::vector<int> ctrl_clients_;
    std::string recv_buf_;
    std::vector<std::pair<int, std::string>> ctrl_bufs_;

    int fb_fd_ = -1;
    uint8_t* fb_ptr_ = nullptr;
    size_t fb_size_ = 0;
    int fb_w_ = 0;
    int fb_h_ = 0;
    int fb_stride_ = 0;
    bool fb_sent_to_client_ = false;
    bool shell_ready_ = false;
    bool shell_sent_ = false;

    LinkCallbacks cb_;
};

int create_memfd(const char* name, size_t size);

}  // namespace plx_disp
