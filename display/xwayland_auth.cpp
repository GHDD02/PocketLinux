#include "xwayland_auth.hpp"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/random.h>
#include <unistd.h>

namespace plx_disp {
namespace {

// xauth encodes each field as a big-endian 16-bit length and raw bytes.
void append_field(std::string& out, const std::string& value) {
    out.push_back(static_cast<char>(value.size() >> 8));
    out.push_back(static_cast<char>(value.size() & 255));
    out.append(value);
}

bool write_private(const std::string& path, const std::string& data, mode_t mode) {
    int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL, mode);
    if (fd < 0) return false;
    size_t off = 0;
    while (off < data.size()) {
        ssize_t n = write(fd, data.data() + off, data.size() - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            close(fd);
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return close(fd) == 0;
}

}  // namespace

bool XwaylandAuth::start(const std::string& root) {
    // SO_PEERCRED exposes the Android app UID, whereas Xwayland sees a
    // virtual UID. Use X11's standard cookie authentication for local clients.
    char hostname[256] = {};
    if (gethostname(hostname, sizeof(hostname) - 1) != 0) return false;
    char cookie[16];
    ssize_t n;
    do {
        n = getrandom(cookie, sizeof(cookie), 0);
    } while (n < 0 && errno == EINTR);
    if (n != sizeof(cookie)) return false;

    std::string auth("\x01\x00", 2);  // FamilyLocal
    append_field(auth, hostname);
    append_field(auth, "");  // Any display number on this host
    append_field(auth, "MIT-MAGIC-COOKIE-1");
    append_field(auth, std::string(cookie, sizeof(cookie)));

    std::string dir = root + "/run/user/0/plx-x11-XXXXXX";
    if (!mkdtemp(dir.data())) return false;
    host_dir_ = dir;
    guest_dir_ = dir.substr(root.size());
    return write_private(dir + "/authority", auth, 0600) &&
           write_private(dir + "/start",
                         "#!/bin/sh\nexec /usr/bin/Xwayland \"$@\" -auth \"$XAUTHORITY\"\n", 0700);
}

void XwaylandAuth::set_guest_environment() const {
    if (guest_dir_.empty()) return;
    setenv("XAUTHORITY", (guest_dir_ + "/authority").c_str(), 1);
    setenv("WLR_XWAYLAND", (guest_dir_ + "/start").c_str(), 1);
}

XwaylandAuth::~XwaylandAuth() {
    if (host_dir_.empty()) return;
    unlink((host_dir_ + "/start").c_str());
    unlink((host_dir_ + "/authority").c_str());
    rmdir(host_dir_.c_str());
}

}  // namespace plx_disp
