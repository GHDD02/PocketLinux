#pragma once

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <deque>
#include <string>
#include <vector>

namespace plx_disp {

struct WlMsgOut {
    std::vector<uint8_t> buf;
    std::vector<int> fds;

    WlMsgOut(uint32_t obj_id, uint16_t opcode) {
        buf.resize(8, 0);
        memcpy(buf.data(), &obj_id, 4);
        memcpy(buf.data() + 4, &opcode, 2);
    }

    void u32(uint32_t v) {
        size_t o = buf.size();
        buf.resize(o + 4);
        memcpy(buf.data() + o, &v, 4);
    }

    void i32(int32_t v) {
        u32(static_cast<uint32_t>(v));
    }

    void fixed_double(double v) {
        i32(static_cast<int32_t>(v * 256.0));
    }

    void str(const char* s) {
        if (!s) {
            u32(0);
            return;
        }
        uint32_t len = static_cast<uint32_t>(strlen(s)) + 1;
        uint32_t padded = (len + 3u) & ~3u;
        u32(len);
        size_t o = buf.size();
        buf.resize(o + padded, 0);
        memcpy(buf.data() + o, s, len);
    }

    void array(const void* data, uint32_t len) {
        uint32_t padded = (len + 3u) & ~3u;
        u32(len);
        if (len > 0) {
            size_t o = buf.size();
            buf.resize(o + padded, 0);
            memcpy(buf.data() + o, data, len);
        }
    }

    void fd(int f) {
        fds.push_back(f);
    }

    void finalize() {
        uint16_t sz = static_cast<uint16_t>(buf.size());
        memcpy(buf.data() + 6, &sz, 2);
    }
};

struct WlMsgIn {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t off = 0;
    std::deque<int>* fds = nullptr;

    bool read_u32(uint32_t& out) {
        if (off + 4 > size) return false;
        memcpy(&out, data + off, 4);
        off += 4;
        return true;
    }

    bool read_i32(int32_t& out) {
        uint32_t v = 0;
        if (!read_u32(v)) return false;
        out = static_cast<int32_t>(v);
        return true;
    }

    bool read_str(std::string& out) {
        uint32_t len = 0;
        if (!read_u32(len)) return false;
        if (len == 0) {
            out.clear();
            return true;
        }
        uint32_t padded = (len + 3u) & ~3u;
        if (off + padded > size) return false;
        out.assign(reinterpret_cast<const char*>(data + off), len > 0 ? len - 1 : 0);
        off += padded;
        return true;
    }

    bool read_array(std::vector<uint8_t>& out) {
        uint32_t len = 0;
        if (!read_u32(len)) return false;
        uint32_t padded = (len + 3u) & ~3u;
        if (off + padded > size) return false;
        out.assign(data + off, data + off + len);
        off += padded;
        return true;
    }

    bool read_fd(int& out) {
        if (!fds || fds->empty()) return false;
        out = fds->front();
        fds->pop_front();
        return true;
    }
};

inline bool send_msg_blocking_retry(int sock, const void* data, size_t len, const std::vector<int>& fds) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    bool sent_fds = fds.empty();
    while (sent < len) {
        struct iovec iov{const_cast<uint8_t*>(p + sent), len - sent};
        struct msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        alignas(struct cmsghdr) char cbuf[256];
        if (!sent_fds) {
            size_t fd_bytes = fds.size() * sizeof(int);
            if (CMSG_SPACE(fd_bytes) <= sizeof(cbuf)) {
                memset(cbuf, 0, sizeof(cbuf));
                msg.msg_control = cbuf;
                msg.msg_controllen = CMSG_SPACE(fd_bytes);
                struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
                cmsg->cmsg_level = SOL_SOCKET;
                cmsg->cmsg_type = SCM_RIGHTS;
                cmsg->cmsg_len = CMSG_LEN(fd_bytes);
                memcpy(CMSG_DATA(cmsg), fds.data(), fd_bytes);
            }
        }
        ssize_t n = sendmsg(sock, &msg, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
            sent_fds = true;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            usleep(1000);
            continue;
        } else {
            return false;
        }
    }
    return true;
}

inline ssize_t recv_with_fds(int sock, uint8_t* buf, size_t cap, std::deque<int>& fd_queue) {
    struct iovec iov{buf, cap};
    alignas(struct cmsghdr) char cbuf[256];
    memset(cbuf, 0, sizeof(cbuf));
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);
    ssize_t n = recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
    if (n <= 0) return n;
    for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
            size_t count = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            const int* fds = reinterpret_cast<const int*>(CMSG_DATA(cmsg));
            for (size_t i = 0; i < count; ++i) {
                fd_queue.push_back(fds[i]);
            }
        }
    }
    return n;
}

}  // namespace plx_disp
