#include "link_server.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <sstream>

#include "wl_wire.hpp"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

namespace plx_disp {

int create_memfd(const char* name, size_t size) {
    int fd = static_cast<int>(syscall(__NR_memfd_create, name, MFD_CLOEXEC));
    if (fd < 0) return -1;
    if (size > 0 && ftruncate(fd, static_cast<off_t>(size)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

namespace {

std::string escape_clip(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\r') continue;
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}

std::string unescape_clip(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            ++i;
            out += (s[i] == 'n') ? '\n' : s[i];
        } else {
            out += s[i];
        }
    }
    return out;
}

}  // namespace

LinkServer::LinkServer() = default;

LinkServer::~LinkServer() {
    stop();
}

bool LinkServer::start(const std::string& abstract_name, const std::string& control_sock_path,
                       int init_w, int init_h, LinkCallbacks cb) {
    cb_ = std::move(cb);
    if (!ensure_fb(init_w > 0 ? init_w : 1280, init_h > 0 ? init_h : 720)) {
        fprintf(stderr, "[host] failed to allocate framebuffer memfd\n");
        return false;
    }

    listen_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        perror("[host] link socket");
        return false;
    }
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    size_t nlen = abstract_name.size();
    if (nlen + 1 >= sizeof(addr.sun_path)) {
        fprintf(stderr, "[host] abstract socket name too long\n");
        return false;
    }
    addr.sun_path[0] = '\0';
    memcpy(addr.sun_path + 1, abstract_name.data(), nlen);
    socklen_t alen = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + nlen);
    if (bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), alen) != 0) {
        perror("[host] link bind");
        return false;
    }
    if (listen(listen_fd_, 4) != 0) {
        perror("[host] link listen");
        return false;
    }

    if (!control_sock_path.empty()) {
        ctrl_path_ = control_sock_path;
        unlink(ctrl_path_.c_str());
        ctrl_listen_fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (ctrl_listen_fd_ >= 0) {
            struct sockaddr_un caddr{};
            caddr.sun_family = AF_UNIX;
            if (ctrl_path_.size() < sizeof(caddr.sun_path)) {
                memcpy(caddr.sun_path, ctrl_path_.c_str(), ctrl_path_.size() + 1);
                if (bind(ctrl_listen_fd_, reinterpret_cast<struct sockaddr*>(&caddr), sizeof(caddr)) == 0 &&
                    listen(ctrl_listen_fd_, 8) == 0) {
                    chmod(ctrl_path_.c_str(), 0666);
                } else {
                    close(ctrl_listen_fd_);
                    ctrl_listen_fd_ = -1;
                }
            } else {
                close(ctrl_listen_fd_);
                ctrl_listen_fd_ = -1;
            }
        }
    }
    return true;
}

void LinkServer::stop() {
    close_client();
    for (int fd : ctrl_clients_) close(fd);
    ctrl_clients_.clear();
    input_fd_ = -1;
    editor_fd_ = -1;
    ctrl_bufs_.clear();
    if (ctrl_listen_fd_ >= 0) {
        close(ctrl_listen_fd_);
        ctrl_listen_fd_ = -1;
    }
    if (!ctrl_path_.empty()) {
        unlink(ctrl_path_.c_str());
        ctrl_path_.clear();
    }
    if (listen_fd_ >= 0) {
        close(listen_fd_);
        listen_fd_ = -1;
    }
    free_fb();
}

void LinkServer::free_fb() {
    if (fb_ptr_ && fb_ptr_ != MAP_FAILED) {
        munmap(fb_ptr_, fb_size_);
    }
    fb_ptr_ = nullptr;
    fb_size_ = 0;
    if (fb_fd_ >= 0) {
        close(fb_fd_);
        fb_fd_ = -1;
    }
    fb_w_ = fb_h_ = fb_stride_ = 0;
    fb_sent_to_client_ = false;
}

bool LinkServer::ensure_fb(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (w > 4096) w = 4096;
    if (h > 4096) h = 4096;
    if (fb_ptr_ && fb_w_ == w && fb_h_ == h) return true;
    int stride = w * 4;
    size_t sz = static_cast<size_t>(stride) * static_cast<size_t>(h);
    int fd = create_memfd("plx-fb", sz);
    if (fd < 0) return false;
    void* ptr = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return false;
    }
    free_fb();
    fb_fd_ = fd;
    fb_ptr_ = static_cast<uint8_t*>(ptr);
    fb_size_ = sz;
    fb_w_ = w;
    fb_h_ = h;
    fb_stride_ = stride;
    fb_sent_to_client_ = false;
    return true;
}

void LinkServer::close_client() {
    if (client_fd_ >= 0) {
        close(client_fd_);
        client_fd_ = -1;
    }
    recv_buf_.clear();
    fb_sent_to_client_ = false;
    shell_sent_ = false;
}

void LinkServer::accept_client() {
    int fd = accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) return;
    close_client();
    client_fd_ = fd;
    recv_buf_.clear();
    fb_sent_to_client_ = false;
    shell_sent_ = false;
    fprintf(stderr, "[host] Android Link client connected\n");
    send_fb_header();
    if (editor_fd_ >= 0) send_line("j 1\n");
    // Only a reconnect needs a snapshot. A new framebuffer is empty.
    if (shell_ready_) {
        send_snapshot();
        shell_sent_ = true;
        send_line("h\n");
    }
}

// Android commits go only to this inherited channel, never to a program
// that happened to connect to the guest's shared control socket.
int LinkServer::create_input_channel() {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair) < 0) return -1;
    if (fcntl(pair[0], F_SETFL, O_NONBLOCK) < 0) {
        close(pair[0]);
        close(pair[1]);
        return -1;
    }
    input_fd_ = pair[0];
    ctrl_clients_.push_back(input_fd_);
    ctrl_bufs_.push_back({input_fd_, ""});
    return pair[1];
}

void LinkServer::accept_control_client() {
    if (ctrl_listen_fd_ < 0) return;
    int fd = accept4(ctrl_listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) return;
    ctrl_clients_.push_back(fd);
    ctrl_bufs_.push_back({fd, ""});
}

void LinkServer::handle_control_io(int fd) {
    auto it = std::find_if(ctrl_bufs_.begin(), ctrl_bufs_.end(),
                           [fd](const auto& p) { return p.first == fd; });
    if (it == ctrl_bufs_.end()) return;
    char buf[4096];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            it->second.append(buf, static_cast<size_t>(n));
            size_t pos;
            while ((pos = it->second.find('\n')) != std::string::npos) {
                std::string line = it->second.substr(0, pos);
                it->second.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                process_control_line(fd, line);
            }
        } else if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            close(fd);
            if (input_fd_ == fd) input_fd_ = -1;
            if (editor_fd_ == fd) {
                editor_fd_ = -1;
                send_line("j 0\n");
            }
            ctrl_clients_.erase(std::remove(ctrl_clients_.begin(), ctrl_clients_.end(), fd), ctrl_clients_.end());
            ctrl_bufs_.erase(it);
            return;
        } else {
            break;
        }
    }
}

void LinkServer::process_control_line(int fd, const std::string& line) {
    // j carries only text-input focus. Drop stale focus if the helper exits.
    if (line.rfind("editor ", 0) == 0) {
        if (input_fd_ >= 0 && fd != input_fd_) return;
        input_generation_ = static_cast<uint32_t>(strtoul(line.c_str() + 7, nullptr, 10));
        editor_fd_ = input_generation_ ? fd : -1;
        send_line(editor_fd_ >= 0 ? "j 1\n" : "j 0\n");
        return;
    }
    if (line.rfind("open ", 0) == 0 && line.size() > 5) {
        send_hand_over("open", line.substr(5));
    } else if (line.rfind("video /", 0) == 0) {
        send_hand_over("video", line.substr(6));
    } else if (line == "sound") {
        if (cb_.on_sound_wake) cb_.on_sound_wake(false);
    } else if (line == "sound record") {
        if (cb_.on_sound_wake) cb_.on_sound_wake(true);
    } else if (line == "virgl") {
        if (cb_.on_virgl_wake) cb_.on_virgl_wake();
    } else if (line == "vulkan") {
        if (cb_.on_vulkan_wake) cb_.on_vulkan_wake();
    }
}

void LinkServer::handle_client_io() {
    if (client_fd_ < 0) return;
    char buf[8192];
    for (;;) {
        ssize_t n = recv(client_fd_, buf, sizeof(buf), 0);
        if (n > 0) {
            recv_buf_.append(buf, static_cast<size_t>(n));
            size_t pos;
            while ((pos = recv_buf_.find('\n')) != std::string::npos) {
                std::string line = recv_buf_.substr(0, pos);
                recv_buf_.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                process_line(line);
            }
        } else if (n == 0) {
            fprintf(stderr, "[host] Android Link client disconnected\n");
            close_client();
            return;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        } else {
            fprintf(stderr, "[host] Android Link read error: %s\n", strerror(errno));
            close_client();
            return;
        }
    }
}

void LinkServer::process_line(const std::string& line) {
    if (line.empty()) return;
    char cmd = line[0];
    switch (cmd) {
        case 'z': {
            int w = 0, h = 0, units = 0;
            if (sscanf(line.c_str() + 1, "%d %d %d", &w, &h, &units) >= 2 &&
                ((w > 0 && h > 0) || (w == 0 && h == 0)) &&
                (units == 0 || (units >= 120 && units <= 420))) {
                if (cb_.on_resize) cb_.on_resize(w, h, units);
            }
            break;
        }
        case 'm': {
            int x = 0, y = 0, b = 0, dx = 0, dy = 0;
            int cnt = sscanf(line.c_str() + 1, "%d %d %d %d %d", &x, &y, &b, &dx, &dy);
            if (cnt >= 3 && cb_.on_pointer) {
                cb_.on_pointer(x, y, b, cnt >= 5, dx, dy);
            }
            break;
        }
        case 'w': {
            int delta = 0;
            if (sscanf(line.c_str() + 1, "%d", &delta) == 1 && cb_.on_wheel) {
                cb_.on_wheel(true, delta);
            }
            break;
        }
        case 'h': {
            int delta = 0;
            if (sscanf(line.c_str() + 1, "%d", &delta) == 1 && cb_.on_wheel) {
                cb_.on_wheel(false, delta);
            }
            break;
        }
        case 'k': {
            int vk = 0, down = 0;
            if (sscanf(line.c_str() + 1, "%d %d", &vk, &down) == 2 && cb_.on_key) {
                cb_.on_key(vk, down != 0);
            }
            break;
        }
        case 't': {
            if (line.size() <= 2) break;
            if (input_fd_ >= 0 && editor_fd_ == input_fd_) {
                // One datagram per commit. The input method drops commits
                // for a previous field even if the compositor reused its ID.
                std::string packet(reinterpret_cast<const char*>(&input_generation_), sizeof(input_generation_));
                packet.append(line, 2);
                if (send(input_fd_, packet.data(), packet.size(), MSG_NOSIGNAL) >= 0) break;
            }
            if (cb_.on_text) cb_.on_text(line.substr(2));
            break;
        }
        case 'p': {
            if (line.size() >= 2 && cb_.on_clipboard) {
                cb_.on_clipboard(unescape_clip(line.substr(2)));
            }
            break;
        }
        case 'f': {
            if (cb_.on_focus) cb_.on_focus();
            break;
        }
        case 'r': {
            if (line.size() > 2 && line[1] == '\t' && cb_.on_spawn) {
                cb_.on_spawn(line.substr(2));
            }
            break;
        }
        case 'D': {
            if (line.size() >= 2 && line[1] == ' ' && cb_.on_dns) {
                cb_.on_dns(line.substr(2));
            }
            break;
        }
        default:
            break;
    }
}

void LinkServer::send_line(const std::string& line) {
    if (client_fd_ < 0) return;
    if (!send_msg_blocking_retry(client_fd_, line.data(), line.size(), {})) {
        close_client();
    }
}

void LinkServer::send_fb_header() {
    if (client_fd_ < 0 || fb_fd_ < 0 || fb_w_ <= 0 || fb_h_ <= 0) return;
    char hdr[128];
    int len = snprintf(hdr, sizeof(hdr), "f %d %d %d 0\n", fb_w_, fb_h_, fb_stride_);
    if (len <= 0) return;
    // Send "f ..." in its own sendmsg() with SCM_RIGHTS so Link.java receives fd with the header line.
    if (!send_msg_blocking_retry(client_fd_, hdr, static_cast<size_t>(len), {fb_fd_})) {
        close_client();
        return;
    }
    fb_sent_to_client_ = true;
}

void LinkServer::send_snapshot() {
    Damage full;
    full.add({0, 0, fb_w_, fb_h_});
    send_damage(full);
}

void LinkServer::send_damage(const Damage& damage) {
    if (client_fd_ < 0 || !fb_sent_to_client_ || !damage.size()) return;
    std::string message("d");
    message.reserve(2 + damage.size() * 20);
    for (const auto& region : damage) {
        char part[64];
        snprintf(part, sizeof(part), " %d %d %d %d", region.left, region.top,
                 region.right - region.left, region.bottom - region.top);
        message += part;
    }
    message += '\n';
    send_line(message);
}

void LinkServer::send_shell_ready() {
    shell_ready_ = true;
    if (shell_sent_ || client_fd_ < 0) return;
    shell_sent_ = true;
    send_line("h\n");
}

void LinkServer::send_cursor_shape(int idc) {
    char msg[64];
    snprintf(msg, sizeof(msg), "q %d\n", idc);
    send_line(msg);
}

void LinkServer::send_cursor_clip(int l, int t, int r, int b) {
    char msg[128];
    snprintf(msg, sizeof(msg), "k %d %d %d %d\n", l, t, r, b);
    send_line(msg);
}

void LinkServer::send_stay_awake(bool on) {
    send_line(on ? "y 1\n" : "y 0\n");
}

void LinkServer::send_recording() {
    send_line("a\n");
}

void LinkServer::send_clipboard(const std::string& text) {
    send_line("p " + escape_clip(text) + "\n");
}

void LinkServer::send_hand_over(const std::string& verb, const std::string& what) {
    send_line("s " + verb + " " + what + "\n");
}

void LinkServer::send_ended(bool restart) {
    send_line(restart ? "x 1\n" : "x 0\n");
}

}  // namespace plx_disp
