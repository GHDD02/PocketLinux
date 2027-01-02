#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../driver/common/sound.hpp"
#include "../runtime/src/sysvshm.hpp"
#include "link_server.hpp"
#include "wl_server.hpp"
#include "xwayland_auth.hpp"

namespace {

void mkdir_p(const std::string& path, mode_t mode) {
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' || i + 1 == path.size()) {
            if (!cur.empty() && cur != "/") {
                mkdir(cur.c_str(), mode);
            }
        }
    }
}

void write_resolv_conf(const std::string& root, const std::string& dns_csv) {
    std::string etc = root + "/etc";
    mkdir_p(etc, 0755);
    std::string content;
    for (size_t pos = 0; pos < dns_csv.size();) {
        size_t comma = dns_csv.find(',', pos);
        std::string ip = dns_csv.substr(pos, comma - pos);
        in6_addr address{};
        if (inet_pton(AF_INET, ip.c_str(), &address) == 1 ||
            inet_pton(AF_INET6, ip.c_str(), &address) == 1) {
            content += "nameserver " + ip + "\n";
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }

    // Do not leak lookups to a public resolver on loss of the default
    // network. Replace the file atomically, even when it used to be a symlink.
    const std::string path = etc + "/resolv.conf";
    std::string tmp = path + ".XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0) {
        perror("[host] create temporary resolv.conf");
        return;
    }
    bool ok = fchmod(fd, 0644) == 0;
    for (size_t n = 0; ok && n < content.size();) {
        ssize_t written = write(fd, content.data() + n, content.size() - n);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) ok = false;
        else n += static_cast<size_t>(written);
    }
    if (close(fd) != 0) ok = false;
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
        perror("[host] update resolv.conf");
        unlink(tmp.c_str());
    }
}

pid_t spawn_sound_daemon(const std::string& sound_bin, int sound_fd, sound::Shared* sound_hdr, pid_t& cur_pid) {
    if (sound_bin.empty() || sound_fd < 0 || !sound_hdr) return cur_pid;
    if (cur_pid > 0 || sound_hdr->alive.load(std::memory_order_acquire) != 0) return cur_pid;

    pid_t pid = fork();
    if (pid < 0) {
        perror("[host] fork sound");
        return cur_pid;
    }
    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, nullptr);
        if (sound_fd != 3) {
            dup2(sound_fd, 3);
        } else {
            fcntl(3, F_SETFD, 0);
        }
        // Clear CLOEXEC explicitly on FD 3 (driver/sound expects shm on descriptor 3).
        fcntl(3, F_SETFD, 0);
        for (int fd = 4; fd < 1024; ++fd) close(fd);
        char* argv[] = {const_cast<char*>(sound_bin.c_str()), nullptr};
        execv(sound_bin.c_str(), argv);
        perror("[host] execv sound");
        _exit(127);
    }
    cur_pid = pid;
    sound_hdr->wanted.store(0, std::memory_order_release);
    fprintf(stderr, "[host] spawned sound daemon pid=%d (%s)\n", static_cast<int>(pid), sound_bin.c_str());
    return pid;
}

// Only the explicitly enabled lab build supplies this binary. Never start the
// server during login, pass guest arguments to it, or inherit desktop sockets.
pid_t start_virgl(const std::string& binary, const std::string& socket) {
    if (binary.empty() || socket.size() >= sizeof(sockaddr_un::sun_path)) return -1;
    const pid_t parent = getpid();
    pid_t pid = fork();
    if (pid != 0) return pid;
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() != parent) _exit(1);
    sigset_t empty;
    sigemptyset(&empty);
    sigprocmask(SIG_SETMASK, &empty, nullptr);
    for (int fd = 3; fd < 1024; ++fd) close(fd);
    umask(0077);
    execl(binary.c_str(), binary.c_str(), "--no-fork", "--multi-clients", "--use-gles",
          "--use-egl-surfaceless", "--socket-path", socket.c_str(), (char*)nullptr);
    perror("[host] exec virgl");
    _exit(127);
}

pid_t spawn_vulkan_daemon(const std::string& vulkan_bin,
                          const std::string& vk_sock,
                          bool gpu_enabled,
                          pid_t& cur_pid) {
    if (!gpu_enabled || vulkan_bin.empty() || cur_pid > 0) return cur_pid;
    if (access(vulkan_bin.c_str(), X_OK) != 0) return cur_pid;

    pid_t pid = fork();
    if (pid < 0) {
        perror("[host] fork vulkan");
        return cur_pid;
    }
    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, nullptr);
        for (int fd = 3; fd < 1024; ++fd) close(fd);
        char* argv[] = {
            const_cast<char*>(vulkan_bin.c_str()),
            const_cast<char*>("--listen"),
            const_cast<char*>(vk_sock.c_str()),
            nullptr,
        };
        execv(vulkan_bin.c_str(), argv);
        perror("[host] execv vulkan");
        _exit(127);
    }
    cur_pid = pid;
    fprintf(stderr, "[host] spawned vulkan daemon pid=%d (%s)\n", static_cast<int>(pid), vulkan_bin.c_str());
    return pid;
}

pid_t spawn_guest(const std::string& runtime,
                  const std::string& root,
                  const std::string& phone,
                  const std::string& log_path,
                  int dpi, int width, int height, double scale,
                  int shm_table_fd,
                  const plx_disp::XwaylandAuth& x11,
                  bool gpu_enabled,
                  const std::string& desktop_language,
                  const std::vector<std::string>& guest_cmd, int input_fd = -1) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("[host] fork guest");
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
        // The host consumes signals via signalfd. A guest needs its own
        // SIGCHLD notifications and must respond to normal termination.
        sigset_t empty;
        sigemptyset(&empty);
        if (sigprocmask(SIG_SETMASK, &empty, nullptr) < 0) _exit(127);
        // Clean child environment for Debian 13 Wayland / Labwc session.
        clearenv();
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        setenv("HOME", "/root", 1);
        setenv("USER", "root", 1);
        setenv("LOGNAME", "root", 1);
        setenv("TERM", "xterm-256color", 1);
        setenv("LANG", "C.UTF-8", 1);
        setenv("XDG_RUNTIME_DIR", "/run/user/0", 1);
        setenv("XDG_SESSION_TYPE", "wayland", 1);
        if (!desktop_language.empty()) {
            // Search user configuration first, then the app profile and the
            // original Debian defaults. The profile lives only under /run.
            setenv("XDG_CONFIG_DIRS", "/run/pocket/desktop:/etc/xdg", 1);
            setenv("POCKETLINUX_LANGUAGE", desktop_language.c_str(), 1);
        }
        setenv("WAYLAND_DISPLAY", "wayland-pocket", 1);
        setenv("WLR_BACKENDS", "wayland", 1);
        setenv("WLR_RENDERER", "pixman", 1);
        setenv("WLR_NO_HARDWARE_CURSORS", "1", 1);
        x11.set_guest_environment();
        if (input_fd >= 0 && fcntl(input_fd, F_SETFD, 0) == 0) {
            setenv("POCKETLINUX_INPUT_FD", std::to_string(input_fd).c_str(), 1);
        }
        setenv("POCKETLINUX_SCALE", std::to_string(scale).c_str(), 1);
        width = static_cast<int>(width / scale + 0.5);
        height = static_cast<int>(height / scale + 0.5);
        setenv("POCKETLINUX_WIDTH", std::to_string(width).c_str(), 1);
        setenv("POCKETLINUX_HEIGHT", std::to_string(height).c_str(), 1);
        setenv("POCKETLINUX_DPI", std::to_string(dpi).c_str(), 1);
        if (gpu_enabled) {
            setenv("POCKETLINUX_GPU", "1", 1);
            setenv("POCKETLINUX_VK_SOCK", "/run/pocket/vk.sock", 1);
            setenv("VK_ICD_FILENAMES", "/usr/share/vulkan/icd.d/pocket_icd.aarch64.json", 1);
        } else {
            setenv("POCKETLINUX_GPU", "0", 1);
        }

        std::vector<std::string> args;
        args.push_back(runtime);
        args.push_back("--inherit-env"); // clearenv() above limits this to guest variables.
        if (shm_table_fd >= 0) {
            if (fcntl(shm_table_fd, F_SETFD, 0) < 0) _exit(127);
            args.push_back("--shm-table-fd");
            args.push_back(std::to_string(shm_table_fd));
        }
        args.push_back("--root");
        args.push_back(root);
        if (!phone.empty()) {
            args.push_back("--phone");
            args.push_back(phone);
        }
        if (!log_path.empty()) {
            args.push_back("--log");
            args.push_back(log_path);
        }
        args.push_back("--");
        if (!guest_cmd.empty()) {
            for (const auto& a : guest_cmd) args.push_back(a);
        } else {
            args.push_back("/bin/sh");
            args.push_back("/usr/local/bin/pocketlinux-session");
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (auto& s : args) argv.push_back(s.data());
        argv.push_back(nullptr);
        execv(runtime.c_str(), argv.data());
        perror("[host] execv runtime");
        _exit(127);
    }
    setpgid(pid, pid);
    return pid;
}

void usage() {
    fprintf(stderr,
            "Usage: pocketlinux-host --socket <name> --root <dir> --runtime <libpocketlinux.so>\n"
            "                        [--sound <libpntsound.so>] [--vulkan <libpntvk.so>] [--gpu <0|1>]\n"
            "                        [--phone <dir>] [--size WxH] [--dpi N] [--plasma-scale 120ths] [--dns ip,ip]\n"
            "                        [--log <file>] [--desktop-language en|ru] [--terminal | --guest-cmd <prog> [args...]]\n");
}

}  // namespace

int main(int argc, char** argv) {
    std::string sock_name;
    std::string root;
    std::string runtime;
    std::string sound_bin;
    std::string vulkan_bin, virgl_bin;
    int gpu_flag = -1;
    bool terminal = false;
    std::string phone;
    std::string dns;
    std::string desktop_language;
    std::string log_path;
    bool plasma = false;
    double scale = 1.0;
    int width = 1280, height = 720, dpi = 160;
    std::vector<std::string> guest_cmd;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--socket" && i + 1 < argc) sock_name = argv[++i];
        else if (a == "--root" && i + 1 < argc) root = argv[++i];
        else if (a == "--runtime" && i + 1 < argc) runtime = argv[++i];
        else if (a == "--sound" && i + 1 < argc) sound_bin = argv[++i];
        else if (a == "--virgl" && i + 1 < argc) virgl_bin = argv[++i];
        else if (a == "--vulkan" && i + 1 < argc) vulkan_bin = argv[++i];
        else if (a == "--desktop-language" && i + 1 < argc) desktop_language = argv[++i];
        else if (a == "--terminal") terminal = true;
        else if (a == "--gpu" && i + 1 < argc) gpu_flag = atoi(argv[++i]) != 0 ? 1 : 0;
        else if (a == "--phone" && i + 1 < argc) phone = argv[++i];
        else if (a == "--dns" && i + 1 < argc) dns = argv[++i];
        else if (a == "--log" && i + 1 < argc) log_path = argv[++i];
        else if (a == "--plasma-scale" && i + 1 < argc) {
            int units = atoi(argv[++i]);
            if (units < 120 || units > 420) return 2;
            scale = units / 120.0;
            plasma = true;
        }
        else if (a == "--dpi" && i + 1 < argc) dpi = atoi(argv[++i]);
        else if (a == "--size" && i + 1 < argc) {
            int w = 0, h = 0;
            if (sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
                width = w;
                height = h;
            }
        } else if (a == "--guest-cmd") {
            for (int j = i + 1; j < argc; ++j) guest_cmd.push_back(argv[j]);
            break;
        } else if (a == "--help" || a == "-h") {
            usage();
            return 0;
        }
    }

    if (sock_name.empty() || root.empty() || runtime.empty()) {
        usage();
        return 2;
    }

    while (root.size() > 1 && root.back() == '/') root.pop_back();
    if (dpi <= 0) dpi = 160;
    if (terminal) {
        desktop_language.clear();
        // A separate launch path for a broken session script, D-Bus or
        // desktop configuration. Leave the user's normal config intact.
        gpu_flag = 0;
        guest_cmd = {"/usr/bin/labwc", "-C", "/run/pocket", "-S",
                     "/usr/bin/foot -o colors.background=175c73 /bin/bash --noprofile --norc -i"};
        fprintf(stderr, "[host] terminal mode, Pixman, direct Labwc launch\n");
    }

    bool gpu_enabled = false;
    if (gpu_flag == 1) {
        gpu_enabled = true;
    } else if (gpu_flag == 0) {
        gpu_enabled = false;
    } else if (!vulkan_bin.empty()) {
        const char* env_gpu = getenv("POCKETLINUX_GPU");
        gpu_enabled = !(env_gpu && strcmp(env_gpu, "0") == 0);
    }

    // Prepare runtime directories and resolv.conf inside rootfs.
    mkdir_p(root + "/tmp", 01777);
    mkdir_p(root + "/run/user/0", 0700);
    mkdir_p(root + "/run/pocket", 0755);
    mkdir_p(root + "/dev/shm", 01777);
    write_resolv_conf(root, dns);

    // Separate launches (e.g. the desktop and an Android-opened application)
    // still belong to the same guest IPC namespace. Only the guest inherits this fd.
    int shm_table_fd = plx_disp::create_memfd("plx-ipc", sizeof(plx::ShmTable));
    if (shm_table_fd < 0) perror("[host] SysV table unavailable, using per-process tables");

    // Provision sparse shared memory file for libpntsound.so / ALSA pocket plugin.
    std::string sound_shm_path = root + "/run/pocket/sound.shm";
    int sound_fd = open(sound_shm_path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    sound::Shared* sound_hdr = nullptr;
    if (sound_fd >= 0) {
        fchmod(sound_fd, 0666);
        if (ftruncate(sound_fd, static_cast<off_t>(sound::kSize)) == 0) {
            void* m = mmap(nullptr, sound::kHeader, PROT_READ | PROT_WRITE, MAP_SHARED, sound_fd, 0);
            if (m != MAP_FAILED) {
                memset(m, 0, sound::kHeader);
                sound_hdr = static_cast<sound::Shared*>(m);
                sound_hdr->gain.store(0x3F800000u, std::memory_order_relaxed);  // 1.0f
                sound_hdr->mute.store(0, std::memory_order_relaxed);
                sound_hdr->alive.store(0, std::memory_order_relaxed);
                sound_hdr->wanted.store(0, std::memory_order_relaxed);
            }
        }
    }
    pid_t sound_pid = -1;
    pid_t vk_pid = -1;
    pid_t virgl_pid = -1;
    const std::string virgl_sock = root + "/run/pocket/virgl.sock";
    if (!virgl_bin.empty()) unlink(virgl_sock.c_str());
    std::string vk_sock_path = root + "/run/pocket/vk.sock";
    unlink(vk_sock_path.c_str());

    // Block SIGCHLD/SIGTERM/SIGINT and wait via signalfd inside poll() loop.
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGPIPE);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    int sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
    if (sfd < 0) {
        perror("[host] signalfd");
        return 1;
    }

    plx_disp::LinkServer link;
    plx_disp::WlServer wl(link, width, height, dpi, scale);
    plx_disp::XwaylandAuth x11;
    if (access((root + "/usr/bin/Xwayland").c_str(), X_OK) == 0 && !x11.start(root)) {
        perror("[host] could not prepare Xwayland authorization");
        return 1;
    }

    std::string wl_sock = root + "/run/user/0/wayland-pocket";
    std::string ctrl_sock = root + "/run/pocket/control.sock";

    plx_disp::LinkCallbacks cb;
    cb.on_resize = [&](int w, int h, int units) {
        wl.on_resize(w, h, plasma && units ? units / 120.0 : scale);
    };
    cb.on_pointer = [&](int x, int y, int b, bool rel, int dx, int dy) { wl.on_pointer(x, y, b, rel, dx, dy); };
    cb.on_wheel = [&](bool v, int d) { wl.on_wheel(v, d); };
    cb.on_key = [&](int vk, bool down) { wl.on_key(vk, down); };
    cb.on_text = [&](const std::string& utf8) { wl.on_text(utf8); };
    cb.on_clipboard = [&](const std::string& text) { wl.on_android_clipboard(text); };
    cb.on_focus = [&]() { wl.on_focus(); };
    cb.on_spawn = [&](const std::string& cmd) {
        if (!cmd.empty()) {
            spawn_guest(runtime, root, phone, log_path, dpi, width, height, scale, shm_table_fd, x11, gpu_enabled, desktop_language, {"/bin/sh", "-c", cmd});
        }
    };
    cb.on_dns = [&](const std::string& dns_csv) {
        write_resolv_conf(root, dns_csv);
    };
    cb.on_sound_wake = [&](bool recording) {
        if (recording) link.send_recording();
        spawn_sound_daemon(sound_bin, sound_fd, sound_hdr, sound_pid);
    };
    cb.on_virgl_wake = [&]() {
        if (virgl_pid < 0 && !terminal && !virgl_bin.empty())
            virgl_pid = start_virgl(virgl_bin, virgl_sock);
    };
    cb.on_vulkan_wake = [&]() {
        spawn_vulkan_daemon(vulkan_bin, vk_sock_path, gpu_enabled, vk_pid);
    };

    if (!link.start(sock_name, ctrl_sock, width, height, std::move(cb))) {
        close(sfd);
        return 1;
    }
    if (!wl.start(wl_sock)) {
        link.stop();
        close(sfd);
        return 1;
    }

    if (gpu_enabled && !vulkan_bin.empty() && access(vulkan_bin.c_str(), X_OK) == 0) {
        spawn_vulkan_daemon(vulkan_bin, vk_sock_path, gpu_enabled, vk_pid);
    }

    int input_fd = plasma && !terminal ? link.create_input_channel() : -1;
    pid_t guest_pid = spawn_guest(runtime, root, phone, log_path, dpi, width, height, scale, shm_table_fd, x11, gpu_enabled, desktop_language, guest_cmd, input_fd);
    if (input_fd >= 0) close(input_fd);
    if (guest_pid < 0) {
        if (vk_pid > 0) {
            kill(vk_pid, SIGTERM);
            waitpid(vk_pid, nullptr, 0);
            vk_pid = -1;
        }
        unlink(vk_sock_path.c_str());
        wl.stop();
        link.stop();
        close(sfd);
        return 1;
    }
    fprintf(stderr, "[host] spawned guest session pid=%d\n", static_cast<int>(guest_pid));

    int exit_code = 0;
    bool running = true;
    std::vector<struct pollfd> pfds;
    std::vector<int> wl_fds;
    while (running) {
        int timeout = wl.tick_frames();
        if (sound_hdr && sound_hdr->wanted.load(std::memory_order_acquire) &&
            !sound_hdr->alive.load(std::memory_order_acquire) && sound_pid <= 0) {
            spawn_sound_daemon(sound_bin, sound_fd, sound_hdr, sound_pid);
        }

        pfds.clear();
        pfds.push_back({sfd, POLLIN, 0});
        pfds.push_back({link.listen_fd(), POLLIN, 0});
        if (link.client_fd() >= 0) pfds.push_back({link.client_fd(), POLLIN, 0});
        if (link.control_listen_fd() >= 0) pfds.push_back({link.control_listen_fd(), POLLIN, 0});
        for (int cfd : link.control_clients()) pfds.push_back({cfd, POLLIN, 0});

        wl_fds.clear();
        wl.fill_poll_fds(wl_fds);
        for (int wfd : wl_fds) pfds.push_back({wfd, POLLIN, 0});

        int pr = poll(pfds.data(), static_cast<nfds_t>(pfds.size()), timeout);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        wl.tick_frames();

        for (const auto& p : pfds) {
            if ((p.revents & (POLLIN | POLLHUP | POLLERR)) == 0) continue;
            if (p.fd == sfd) {
                struct signalfd_siginfo si{};
                while (read(sfd, &si, sizeof(si)) == sizeof(si)) {
                    if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT) {
                        running = false;
                    } else if (si.ssi_signo == SIGCHLD) {
                        int st = 0;
                        pid_t wp;
                        while ((wp = waitpid(-1, &st, WNOHANG)) > 0) {
                            if (wp == sound_pid) {
                                sound_pid = -1;
                            } else if (wp == virgl_pid) {
                                virgl_pid = -1;
                                unlink(virgl_sock.c_str());
                            } else if (wp == vk_pid) {
                                vk_pid = -1;
                            } else if (wp == guest_pid) {
                                exit_code = WIFEXITED(st) ? WEXITSTATUS(st) : (128 + WTERMSIG(st));
                                fprintf(stderr, "[host] guest %s %d\n",
                                        WIFEXITED(st) ? "exit code" : "signal",
                                        WIFEXITED(st) ? exit_code : WTERMSIG(st));
                                guest_pid = -1;
                                running = false;
                            }
                        }
                    }
                }
            } else if (p.fd == link.listen_fd()) {
                link.accept_client();
            } else if (p.fd == link.client_fd()) {
                link.handle_client_io();
            } else if (p.fd == link.control_listen_fd()) {
                link.accept_control_client();
            } else if (std::find(link.control_clients().begin(), link.control_clients().end(), p.fd) !=
                       link.control_clients().end()) {
                link.handle_control_io(p.fd);
            } else {
                wl.handle_fd(p.fd);
            }
        }
    }

    if (virgl_pid > 0) {
        kill(virgl_pid, SIGKILL);
        waitpid(virgl_pid, nullptr, 0);
        unlink(virgl_sock.c_str());
    }
    if (vk_pid > 0) {
        kill(vk_pid, SIGTERM);
        waitpid(vk_pid, nullptr, 0);
        vk_pid = -1;
    }
    unlink(vk_sock_path.c_str());

    if (sound_pid > 0) {
        kill(sound_pid, SIGTERM);
        waitpid(sound_pid, nullptr, 0);
        sound_pid = -1;
    }
    if (guest_pid > 0) {
        kill(-guest_pid, SIGTERM);
        for (int i = 0; i < 20; ++i) {
            int st = 0;
            if (waitpid(guest_pid, &st, WNOHANG) == guest_pid) {
                guest_pid = -1;
                break;
            }
            usleep(50000);
        }
        if (guest_pid > 0) {
            kill(-guest_pid, SIGKILL);
            waitpid(guest_pid, nullptr, 0);
        }
    }
    if (sound_hdr) {
        munmap(sound_hdr, sound::kHeader);
        sound_hdr = nullptr;
    }
    if (sound_fd >= 0) {
        close(sound_fd);
        sound_fd = -1;
    }
    unlink(sound_shm_path.c_str());
    if (shm_table_fd >= 0) close(shm_table_fd);

    // Let Android show the process error instead of treating a crash as logout.
    if (exit_code == 0) link.send_ended(false);
    wl.stop();
    link.stop();
    close(sfd);
    return exit_code;
}
