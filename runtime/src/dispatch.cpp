#include <errno.h>
#include <fcntl.h>
#include <sys/inotify.h>
#include <linux/openat2.h>
#include <linux/sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "arch.hpp"
#include "elf_loader.hpp"
#include "fakeroot.hpp"
#include "path.hpp"
#include "path_scratch.hpp"
#include "rt_util.hpp"
#include "state.hpp"
#include "seccomp.hpp"
#include "sysvshm.hpp"

namespace plx {

namespace {

constexpr uint64_t kSigBitSys = 1ull << (SIGSYS - 1);

long handle_openat(int dirfd, const char* path, int flags, uint32_t mode) {
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    bool exclusive = (flags & (O_CREAT | O_EXCL)) == (O_CREAT | O_EXCL);
    bool follow = !(flags & O_NOFOLLOW) && !exclusive;
    int rc = resolve_path(dirfd, path, host, sizeof(host), follow);
    if (rc < 0) return rc;
    if (g_state.fakeroot && is_inside_rootfs(host) && !(flags & O_PATH) &&
        ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE))
        return fakeroot_open(host, flags, mode);
    return raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(host), flags, mode);
}

long handle_mkdirat(int dirfd, const char* path, uint32_t mode) {
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    int rc = resolve_path(dirfd, path, host, sizeof(host), false);
    if (rc < 0) return rc;
    if (g_state.fakeroot && is_inside_rootfs(host)) return fakeroot_mkdir(host, mode);
    return raw_syscall3(__NR_mkdirat, AT_FDCWD, reinterpret_cast<long>(host), mode);
}

long handle_newfstatat(int dirfd, const char* path, KernelStat* st, int flags) {
    if ((flags & AT_EMPTY_PATH) && (!path || path[0] == '\0')) {
        long r = raw_syscall4(__NR_newfstatat, dirfd, reinterpret_cast<long>(""),
                              reinterpret_cast<long>(st), flags);
        if (r == 0) fakeroot_patch_kstat(nullptr, dirfd, false, st);
        return r;
    }
    bool nofollow = (flags & AT_SYMLINK_NOFOLLOW) && path && *path && path[rt_strlen(path) - 1] != '/';
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    int rc = resolve_path(dirfd, path, host, sizeof(host), !nofollow);
    if (rc < 0) return rc;
    long r = raw_syscall4(__NR_newfstatat, AT_FDCWD, reinterpret_cast<long>(host),
                          reinterpret_cast<long>(st), flags);
    if (r == 0) fakeroot_patch_kstat(host, -1, nofollow, st);
    return r;
}

#ifdef __NR_statx
long handle_statx(int dirfd, const char* path, int flags, uint32_t mask, KernelStatx* stx) {
    if ((flags & AT_EMPTY_PATH) && (!path || path[0] == '\0')) {
        long r = raw_syscall5(__NR_statx, dirfd, reinterpret_cast<long>(""), flags, mask, reinterpret_cast<long>(stx));
        if (r == 0) fakeroot_patch_statx(nullptr, dirfd, false, stx);
        return r;
    }
    bool nofollow = (flags & AT_SYMLINK_NOFOLLOW) && path && *path && path[rt_strlen(path) - 1] != '/';
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    int rc = resolve_path(dirfd, path, host, sizeof(host), !nofollow);
    if (rc < 0) return rc;
    long r = raw_syscall5(__NR_statx, AT_FDCWD, reinterpret_cast<long>(host), flags, mask, reinterpret_cast<long>(stx));
    if (r == 0) fakeroot_patch_statx(host, -1, nofollow, stx);
    return r;
}
#endif

long handle_readlinkat(int dirfd, const char* path, char* buf, size_t bufsiz) {
    if (!path || !buf) return -EFAULT;
    if (bufsiz == 0) return -EINVAL;
    if (!*path) return raw_syscall4(__NR_readlinkat, dirfd, reinterpret_cast<long>(path),
                                    reinterpret_cast<long>(buf), static_cast<long>(bufsiz));

    // Resolve up to final symlink without following it, capturing virtual path.
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    auto& vpath = scratch[1];
    int rc = resolve_path(dirfd, path, host, sizeof(host), false, nullptr, vpath, sizeof(vpath));
    if (rc < 0) return rc;

    // Check /proc/self/exe and /proc/<self_pid>/exe -> return virtual executable path!
    bool is_self_exe = (rt_strcmp(vpath, "/proc/self/exe") == 0);
    uint32_t peer_pid = 0;
    if (!is_self_exe && rt_strncmp(vpath, "/proc/", 6) == 0) {
        uint64_t pid = 0;
        const char* p = vpath + 6;
        int cur_pid = static_cast<int>(raw_syscall0(__NR_getpid));
        if (rt_dec_to_u64(p, pid) && pid > 0 && pid <= INT32_MAX) {
            while (*p >= '0' && *p <= '9') ++p;
            if (rt_strcmp(p, "/exe") == 0) {
                is_self_exe = static_cast<int>(pid) == cur_pid;
                if (!is_self_exe) peer_pid = static_cast<uint32_t>(pid);
            }
        }
    }
    if (is_self_exe && g_state.exe_vpath[0] == '/') {
        size_t l = rt_strlen(g_state.exe_vpath);
        if (l > bufsiz) l = bufsiz;
        rt_memcpy(buf, g_state.exe_vpath, l);
        return static_cast<long>(l);
    }

    if (rt_strncmp(vpath, "/proc/", 6) != 0)
        return raw_syscall4(__NR_readlinkat, AT_FDCWD, reinterpret_cast<long>(host),
                            reinterpret_cast<long>(buf), static_cast<long>(bufsiz));

    // Translate the complete proc target before applying the caller's buffer limit.
    auto& target = scratch[2];
    auto& guest = scratch[3];
    long r = raw_syscall4(__NR_readlinkat, AT_FDCWD, reinterpret_cast<long>(host),
                          reinterpret_cast<long>(target), sizeof(target) - 1);
    if (r <= 0) return r;
    target[r] = '\0';
    // Honor procfs visibility first. Only substitute a known session peer
    // running our own loader. Normal /proc/*/fd links retain their semantics.
    bool known = false;
    if (peer_pid) {
        long self = raw_syscall4(__NR_readlinkat, AT_FDCWD, reinterpret_cast<long>("/proc/self/exe"),
                                 reinterpret_cast<long>(guest), sizeof(guest) - 1);
        known = self == r && rt_strncmp(guest, target, r) == 0 &&
                get_peer_image(peer_pid, guest, sizeof(guest));
    }
    const char* result = known || host_to_guest_path(target, guest, sizeof(guest)) == 0 ? guest : target;
    size_t n = rt_strlen(result);
    if (n > bufsiz) n = bufsiz;
    rt_memcpy(buf, result, n);
    return static_cast<long>(n);
}

long handle_chdir(const char* path) {
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    auto& vpath = scratch[1];
    int rc = resolve_path(AT_FDCWD, path, host, sizeof(host), true, nullptr, vpath, sizeof(vpath));
    if (rc < 0) return rc;
    long r = raw_syscall1(__NR_chdir, reinterpret_cast<long>(host));
    if (r == 0) rt_str_copy(g_state.cwd_vpath, sizeof(g_state.cwd_vpath), vpath);
    return r;
}

long handle_getcwd(char* buf, size_t size) {
    if (!buf || size == 0) return -EINVAL;
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    long r = raw_syscall2(__NR_getcwd, reinterpret_cast<long>(host), sizeof(host));
    if (r < 0) return r;
    auto& guest = scratch[1];
    if (host_to_guest_path(host, guest, sizeof(guest)) < 0) {
        rt_str_copy(guest, sizeof(guest), g_state.cwd_vpath[0] ? g_state.cwd_vpath : "/");
    }
    size_t need = rt_strlen(guest) + 1;
    if (need > size) return -ERANGE;
    rt_memcpy(buf, guest, need);
    return static_cast<long>(need);
}

void publish_peer(bool connecting) {
    if (!g_state.fakeroot || !g_state.shm_table) return;
    const uint64_t pid = raw_syscall0(__NR_getpid);
    auto& peer = g_state.shm_table->peers[pid % kPeerSlots];
    set_peer_image(pid, connecting ? g_state.exe_vpath : nullptr);
    if (connecting) {
        peer.uid.store((pid << 32) | g_state.veuid);
        peer.gid.store((pid << 32) | g_state.vegid);
    } else {
        auto uid = peer.uid.load();
        if ((uid >> 32) == pid) peer.uid.compare_exchange_strong(uid, 0);
    }
}

// For D-Bus EXTERNAL, a guest server needs the same identity that the
// connecting client sees. Leave host peers and unrelated sessions untouched.
long handle_getsockopt(int fd, int level, int opt, long value, long length) {
    long rc = raw_syscall5(__NR_getsockopt, fd, level, opt, value, length);
    if (rc || level != SOL_SOCKET || opt != SO_PEERCRED || !g_state.fakeroot ||
        !g_state.shm_table || *reinterpret_cast<socklen_t*>(length) != sizeof(ucred)) return rc;
    auto* cred = reinterpret_cast<ucred*>(value);
    if (cred->pid <= 0 || cred->uid != raw_syscall0(__NR_geteuid) ||
        cred->gid != raw_syscall0(__NR_getegid)) return rc;
    const auto pid = static_cast<uint32_t>(cred->pid);
    auto& peer = g_state.shm_table->peers[pid % kPeerSlots];
    uint64_t uid = peer.uid.load(), gid = peer.gid.load();
    if ((uid >> 32) == pid && (gid >> 32) == pid) {
        cred->uid = static_cast<uid_t>(uid);
        cred->gid = static_cast<gid_t>(gid);
    }
    return rc;
}

// GIO sends its own credentials explicitly. The kernel must always see
// the app's real identity, never guest root. Keep the caller's buffer intact.
long handle_sendmsg(int fd, const msghdr* msg, int flags) {
    if (g_state.fakeroot && msg && msg->msg_control &&
        msg->msg_controllen >= CMSG_LEN(sizeof(ucred)) &&
        msg->msg_controllen <= CMSG_SPACE(sizeof(ucred))) {
        msghdr copy = *msg;
        alignas(cmsghdr) unsigned char storage[CMSG_SPACE(sizeof(ucred))]{};
        rt_memcpy(storage, msg->msg_control, msg->msg_controllen);
        copy.msg_control = storage;
        auto* header = reinterpret_cast<cmsghdr*>(storage);
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_CREDENTIALS &&
            header->cmsg_len == CMSG_LEN(sizeof(ucred))) {
            auto* sender = reinterpret_cast<ucred*>(CMSG_DATA(header));
            if (sender->pid == raw_syscall0(__NR_getpid) && sender->uid == g_state.veuid &&
                sender->gid == g_state.vegid) {
                sender->uid = raw_syscall0(__NR_geteuid);
                sender->gid = raw_syscall0(__NR_getegid);
                return raw_syscall3(__NR_sendmsg, fd, reinterpret_cast<long>(&copy), flags);
            }
        }
    }
    return raw_syscall3(__NR_sendmsg, fd, reinterpret_cast<long>(msg), flags);
}

long handle_unix_sockaddr(long nr, int sockfd, const struct sockaddr* addr, uint32_t addrlen) {
    if (!addr || addrlen < sizeof(sa_family_t) || addr->sa_family != AF_UNIX) {
        return raw_syscall3(nr, sockfd, reinterpret_cast<long>(addr), addrlen);
    }
    if (nr == __NR_connect) publish_peer(true);
    const auto* sun = reinterpret_cast<const struct sockaddr_un*>(addr);
    // Abstract Unix sockets start with '\0' -> pass straight through.
    if (addrlen <= sizeof(sa_family_t) || sun->sun_path[0] == '\0') {
        return raw_syscall3(nr, sockfd, reinterpret_cast<long>(addr), addrlen);
    }
    char gpath[sizeof(sun->sun_path) + 1];
    size_t plen = addrlen - sizeof(sa_family_t);
    if (plen > sizeof(sun->sun_path)) plen = sizeof(sun->sun_path);
    rt_memcpy(gpath, sun->sun_path, plen);
    gpath[plen] = '\0';

    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    int rc = resolve_path(AT_FDCWD, gpath, host, sizeof(host), false);
    if (rc < 0) return rc;

    struct sockaddr_un nsun{};
    nsun.sun_family = AF_UNIX;
    size_t hlen = rt_strlen(host);
    if (hlen < sizeof(nsun.sun_path)) {
        rt_memcpy(nsun.sun_path, host, hlen + 1);
        return raw_syscall3(nr, sockfd, reinterpret_cast<long>(&nsun),
                            static_cast<long>(sizeof(sa_family_t) + hlen + 1));
    }
    // Host path >= 108 bytes: open parent directory with O_PATH and bind/connect via /proc/self/fd/<fd>/<base>.
    size_t slash = hlen;
    while (slash > 0 && host[slash - 1] != '/') --slash;
    if (slash == 0 || slash == hlen) return -ENAMETOOLONG;
    const char* base = host + slash;
    auto& parent = scratch[1];
    if (slash == 1) {
        parent[0] = '/';
        parent[1] = '\0';
    } else {
        rt_memcpy(parent, host, slash - 1);
        parent[slash - 1] = '\0';
    }
    long dfd = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(parent), O_PATH | O_CLOEXEC, 0);
    if (dfd < 0) return dfd;
    char num[24];
    rt_u64_to_dec(static_cast<uint64_t>(dfd), num, sizeof(num));
    nsun.sun_path[0] = '\0';
    bool fit = rt_str_append(nsun.sun_path, sizeof(nsun.sun_path), "/proc/self/fd/") &&
               rt_str_append(nsun.sun_path, sizeof(nsun.sun_path), num) &&
               rt_str_append(nsun.sun_path, sizeof(nsun.sun_path), "/") &&
               rt_str_append(nsun.sun_path, sizeof(nsun.sun_path), base);
    if (!fit) {
        raw_syscall1(__NR_close, dfd);
        return -ENAMETOOLONG;
    }
    size_t plen2 = rt_strlen(nsun.sun_path);
    long r = raw_syscall3(nr, sockfd, reinterpret_cast<long>(&nsun),
                          static_cast<long>(sizeof(sa_family_t) + plen2 + 1));
    raw_syscall1(__NR_close, dfd);
    return r;
}

long handle_mprotect_exec(uint64_t addr, uint64_t len, int prot) {
    long r = raw_syscall3(__NR_mprotect, static_cast<long>(addr), static_cast<long>(len), prot);
    if (r == -EACCES && (prot & PROT_EXEC) && len > 0) {
        // Fallback when SELinux blocks execmod on a modified file-backed page:
        // copy into anonymous RW memory, then transition to requested prot.
        long anon = raw_syscall6(__NR_mmap, 0, static_cast<long>(len), PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (anon >= 0 || anon <= -4096) {
            rt_memcpy(reinterpret_cast<void*>(anon), reinterpret_cast<const void*>(addr), len);
            long fixed = raw_syscall5(__NR_mremap, anon, static_cast<long>(len), static_cast<long>(len),
                                      MREMAP_MAYMOVE | MREMAP_FIXED, static_cast<long>(addr));
            if (fixed == static_cast<long>(addr)) {
                return raw_syscall3(__NR_mprotect, static_cast<long>(addr), static_cast<long>(len), prot);
            }
            raw_syscall2(__NR_munmap, anon, static_cast<long>(len));
        }
    }
    return r;
}

long dispatch_syscall(ucontext_t* uc) {
    const long nr = uc_nr(uc);
    const long a0 = uc_arg(uc, 0);
    const long a1 = uc_arg(uc, 1);
    const long a2 = uc_arg(uc, 2);
    const long a3 = uc_arg(uc, 3);
    const long a4 = uc_arg(uc, 4);
    const long a5 = uc_arg(uc, 5);

    switch (nr) {
#if defined(__x86_64__)
        // Match the interfaces used by Bionic and ARM64 glibc. dup2(fd, fd)
        // checks the descriptor but preserves FD_CLOEXEC, unlike dup3.
        case __NR_getpgrp:
            return raw_syscall1(__NR_getpgid, 0);
        case __NR_dup2: {
            int from = static_cast<int>(a0), to = static_cast<int>(a1);
            if (from != to) return raw_syscall3(__NR_dup3, from, to, 0);
            long flags = raw_syscall3(__NR_fcntl, from, F_GETFD, 0);
            return flags < 0 ? flags : to;
        }
        case __NR_poll: {
            int ms = static_cast<int>(a2);
            struct timespec timeout{ms / 1000, (ms % 1000) * 1000000L};
            return raw_syscall5(__NR_ppoll, a0, a1,
                                ms < 0 ? 0 : reinterpret_cast<long>(&timeout), 0, 8);
        }
        case __NR_epoll_wait:
            return raw_syscall6(__NR_epoll_pwait, a0, a1, a2, a3, 0, 8);
#endif
        // ---- Path *at syscalls ----
        case __NR_openat:
            return handle_openat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                 static_cast<int>(a2), static_cast<uint32_t>(a3));
#ifdef __NR_openat2
        case __NR_openat2: {
            if (!a2 || a3 < 24) return -EINVAL;
            auto* how = reinterpret_cast<const struct open_how*>(a2);
            return handle_openat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                 static_cast<int>(how->flags), static_cast<uint32_t>(how->mode));
        }
#endif
        case __NR_newfstatat:
            return handle_newfstatat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                     reinterpret_cast<KernelStat*>(a2), static_cast<int>(a3));
#ifdef __NR_statx
        case __NR_statx:
            return handle_statx(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                static_cast<int>(a2), static_cast<uint32_t>(a3),
                                reinterpret_cast<KernelStatx*>(a4));
#endif
        case __NR_faccessat: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(static_cast<int>(a0), reinterpret_cast<const char*>(a1), host, sizeof(host), true);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_faccessat, AT_FDCWD, reinterpret_cast<long>(host), a2);
        }
#ifdef __NR_faccessat2
        case __NR_faccessat2: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            bool follow = (a3 & AT_SYMLINK_NOFOLLOW) == 0;
            int rc = resolve_path(static_cast<int>(a0), reinterpret_cast<const char*>(a1), host, sizeof(host), follow);
            if (rc < 0) return rc;
            return raw_syscall4(__NR_faccessat2, AT_FDCWD, reinterpret_cast<long>(host), a2, a3);
        }
#endif
        case __NR_readlinkat:
            return handle_readlinkat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                     reinterpret_cast<char*>(a2), static_cast<size_t>(a3));
        case __NR_setxattr:
        case __NR_lsetxattr:
        case __NR_fsetxattr:
        case __NR_getxattr:
        case __NR_lgetxattr:
        case __NR_fgetxattr:
        case __NR_listxattr:
        case __NR_llistxattr:
        case __NR_flistxattr:
        case __NR_removexattr:
        case __NR_lremovexattr:
        case __NR_fremovexattr:
            return sys_xattr(nr, a0, a1, a2, a3, a4);
        case __NR_umask: {
            long old = raw_syscall1(__NR_umask, a0);
            if (old >= 0) g_state.creation_mask.store(a0 & 0777, std::memory_order_relaxed);
            return old;
        }
        case __NR_mkdirat:
            return handle_mkdirat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                  static_cast<uint32_t>(a2));
        case __NR_unlinkat: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(static_cast<int>(a0), reinterpret_cast<const char*>(a1), host, sizeof(host), false);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(host), a2);
        }
        case __NR_renameat:
#ifdef __NR_renameat2
        case __NR_renameat2:
#endif
        {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& h1 = scratch[0];
            auto& h2 = scratch[1];
            int rc1 = resolve_path(static_cast<int>(a0), reinterpret_cast<const char*>(a1), h1, sizeof(h1), false);
            if (rc1 < 0) return rc1;
            int rc2 = resolve_path(static_cast<int>(a2), reinterpret_cast<const char*>(a3), h2, sizeof(h2), false);
            if (rc2 < 0) return rc2;
#ifdef __NR_renameat2
            if (nr == __NR_renameat2) {
                return raw_syscall5(__NR_renameat2, AT_FDCWD, reinterpret_cast<long>(h1),
                                    AT_FDCWD, reinterpret_cast<long>(h2), a4);
            }
#endif
            return raw_syscall4(__NR_renameat, AT_FDCWD, reinterpret_cast<long>(h1),
                                AT_FDCWD, reinterpret_cast<long>(h2));
        }
        case __NR_linkat: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& h1 = scratch[0];
            auto& h2 = scratch[1];
            bool follow = (a4 & AT_SYMLINK_FOLLOW) != 0;
            int rc1 = resolve_path(static_cast<int>(a0), reinterpret_cast<const char*>(a1), h1, sizeof(h1), follow);
            if (rc1 < 0) return rc1;
            int rc2 = resolve_path(static_cast<int>(a2), reinterpret_cast<const char*>(a3), h2, sizeof(h2), false);
            if (rc2 < 0) return rc2;
            return link_or_backup(h1, h2, a4);
        }
        case __NR_symlinkat: {
            // Do NOT rewrite target (a0) — symlinks store virtual guest paths!
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& hlink = scratch[0];
            int rc = resolve_path(static_cast<int>(a1), reinterpret_cast<const char*>(a2), hlink, sizeof(hlink), false);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_symlinkat, a0, AT_FDCWD, reinterpret_cast<long>(hlink));
        }
        case __NR_mknodat:
            return sys_fakeroot_mknodat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                        static_cast<uint32_t>(a2), static_cast<uint64_t>(a3));
        case __NR_fchmodat:
            return sys_fakeroot_fchmodat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                         static_cast<uint32_t>(a2), 0);
#ifdef __NR_fchmodat2
        case __NR_fchmodat2:
            return sys_fakeroot_fchmodat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                         static_cast<uint32_t>(a2), static_cast<int>(a3));
#endif
        case __NR_fchownat:
            return sys_fakeroot_fchownat(static_cast<int>(a0), reinterpret_cast<const char*>(a1),
                                         static_cast<uint32_t>(a2), static_cast<uint32_t>(a3),
                                         static_cast<int>(a4));
        case __NR_utimensat: {
            if (!a1) return raw_syscall4(__NR_utimensat, a0, 0, a2, a3);
            bool follow = (a3 & AT_SYMLINK_NOFOLLOW) == 0;
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(static_cast<int>(a0), reinterpret_cast<const char*>(a1), host, sizeof(host), follow);
            if (rc < 0) return rc;
            return raw_syscall4(__NR_utimensat, AT_FDCWD, reinterpret_cast<long>(host), a2, a3);
        }
        case __NR_statfs: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), host, sizeof(host), true);
            if (rc < 0) return rc;
            return raw_syscall2(__NR_statfs, reinterpret_cast<long>(host), a1);
        }
        case __NR_truncate: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), host, sizeof(host), true);
            if (rc < 0) return rc;
            return raw_syscall2(__NR_truncate, reinterpret_cast<long>(host), a1);
        }
        case __NR_chdir: return handle_chdir(reinterpret_cast<const char*>(a0));
        case __NR_getcwd: return handle_getcwd(reinterpret_cast<char*>(a0), static_cast<size_t>(a1));
        case __NR_chroot: return 0;
        case __NR_mount:
        case __NR_umount2: return 0;
        case __NR_getsockopt:
            return handle_getsockopt(a0, a1, a2, a3, a4);
        case __NR_sendmsg:
            return handle_sendmsg(a0, reinterpret_cast<const msghdr*>(a1), a2);
        case __NR_bind:
        case __NR_connect:
            return handle_unix_sockaddr(nr, static_cast<int>(a0),
                                        reinterpret_cast<const struct sockaddr*>(a1),
                                        static_cast<uint32_t>(a2));

        // ---- Legacy non-*at syscalls (x86_64) ----
#ifdef __NR_open
        case __NR_open:
            return handle_openat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                 static_cast<int>(a1), static_cast<uint32_t>(a2));
#endif
#ifdef __NR_creat
        case __NR_creat:
            return handle_openat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                 O_CREAT | O_WRONLY | O_TRUNC, static_cast<uint32_t>(a1));
#endif
#ifdef __NR_stat
        case __NR_stat:
            return handle_newfstatat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                     reinterpret_cast<KernelStat*>(a1), 0);
#endif
#ifdef __NR_lstat
        case __NR_lstat:
            return handle_newfstatat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                     reinterpret_cast<KernelStat*>(a1), AT_SYMLINK_NOFOLLOW);
#endif
#ifdef __NR_access
        case __NR_access: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), host, sizeof(host), true);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_faccessat, AT_FDCWD, reinterpret_cast<long>(host), a1);
        }
#endif
#ifdef __NR_readlink
        case __NR_readlink:
            return handle_readlinkat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                     reinterpret_cast<char*>(a1), static_cast<size_t>(a2));
#endif
#ifdef __NR_mkdir
        case __NR_mkdir:
            return handle_mkdirat(AT_FDCWD, reinterpret_cast<const char*>(a0), static_cast<uint32_t>(a1));
#endif
#ifdef __NR_rmdir
        case __NR_rmdir: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), host, sizeof(host), false);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(host), AT_REMOVEDIR);
        }
#endif
#ifdef __NR_unlink
        case __NR_unlink: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), host, sizeof(host), false);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(host), 0);
        }
#endif
#ifdef __NR_rename
        case __NR_rename: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& h1 = scratch[0];
            auto& h2 = scratch[1];
            int rc1 = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), h1, sizeof(h1), false);
            if (rc1 < 0) return rc1;
            int rc2 = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a1), h2, sizeof(h2), false);
            if (rc2 < 0) return rc2;
            return raw_syscall4(__NR_renameat, AT_FDCWD, reinterpret_cast<long>(h1), AT_FDCWD, reinterpret_cast<long>(h2));
        }
#endif
#ifdef __NR_link
        case __NR_link: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& h1 = scratch[0];
            auto& h2 = scratch[1];
            int rc1 = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a0), h1, sizeof(h1), false);
            if (rc1 < 0) return rc1;
            int rc2 = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a1), h2, sizeof(h2), false);
            if (rc2 < 0) return rc2;
            return link_or_backup(h1, h2, 0);
        }
#endif
#ifdef __NR_symlink
        case __NR_symlink: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& hlink = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a1), hlink, sizeof(hlink), false);
            if (rc < 0) return rc;
            return raw_syscall3(__NR_symlinkat, a0, AT_FDCWD, reinterpret_cast<long>(hlink));
        }
#endif
#ifdef __NR_mknod
        case __NR_mknod:
            return sys_fakeroot_mknodat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                        static_cast<uint32_t>(a1), static_cast<uint64_t>(a2));
#endif
#ifdef __NR_chmod
        case __NR_chmod:
            return sys_fakeroot_fchmodat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                         static_cast<uint32_t>(a1), 0);
#endif
#ifdef __NR_chown
        case __NR_chown:
            return sys_fakeroot_fchownat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                         static_cast<uint32_t>(a1), static_cast<uint32_t>(a2), 0);
#endif
#ifdef __NR_lchown
        case __NR_lchown:
            return sys_fakeroot_fchownat(AT_FDCWD, reinterpret_cast<const char*>(a0),
                                         static_cast<uint32_t>(a1), static_cast<uint32_t>(a2), AT_SYMLINK_NOFOLLOW);
#endif

        // ---- Program execution (User-Space ELF + #! loader) ----
        case __NR_execve: {
            int rc = load_and_exec(AT_FDCWD,
                                   reinterpret_cast<const char*>(a0),
                                   reinterpret_cast<const char* const*>(a1),
                                   reinterpret_cast<const char* const*>(a2),
                                   0, uc, nullptr);
            if (rc == 0) return -0x7FFFFFFF;  // Sentinel: uc already replaced!
            return rc;
        }
#ifdef __NR_execveat
        case __NR_execveat: {
            int rc = load_and_exec(static_cast<int>(a0),
                                   reinterpret_cast<const char*>(a1),
                                   reinterpret_cast<const char* const*>(a2),
                                   reinterpret_cast<const char* const*>(a3),
                                   static_cast<int>(a4), uc, nullptr);
            if (rc == 0) return -0x7FFFFFFF;
            return rc;
        }
#endif

        // ---- Fakeroot ----
        case __NR_fstat: {
            long r = raw_syscall2(__NR_fstat, a0, a1);
            if (r == 0) fakeroot_patch_kstat(nullptr, static_cast<int>(a0), false, reinterpret_cast<KernelStat*>(a1));
            return r;
        }
        case __NR_fchmod: return sys_fakeroot_fchmod(static_cast<int>(a0), static_cast<uint32_t>(a1));
        case __NR_fchown: return sys_fakeroot_fchown(static_cast<int>(a0), static_cast<uint32_t>(a1), static_cast<uint32_t>(a2));
        case __NR_getuid:
        case __NR_geteuid:
        case __NR_getresuid:
        case __NR_getgid:
        case __NR_getegid:
        case __NR_getresgid:
        case __NR_setuid:
        case __NR_setgid:
        case __NR_setreuid:
        case __NR_setregid:
        case __NR_setresuid:
        case __NR_setresgid:
        case __NR_setgroups:
        case __NR_getgroups:
        case __NR_capget:
        case __NR_capset:
            return sys_fakeroot_id(nr, uc);

        // ---- mprotect (only trapped when PROT_EXEC is set) ----
        case __NR_mprotect:
            return handle_mprotect_exec(static_cast<uint64_t>(a0), static_cast<uint64_t>(a1), static_cast<int>(a2));

        // ---- Guard SIGSYS and nested seccomp ----
        case __NR_rt_sigaction:
            if (static_cast<int>(a0) == SIGSYS) return 0;  // Never let guest overwrite our handler!
            return raw_syscall4(__NR_rt_sigaction, a0, a1, a2, a3);
        case __NR_rt_sigprocmask: {
            if (a1 && a3 >= 8) {
                uint64_t copy = *reinterpret_cast<const uint64_t*>(a1);
                copy &= ~kSigBitSys;  // Never let guest block SIGSYS!
                return raw_syscall4(__NR_rt_sigprocmask, a0, reinterpret_cast<long>(&copy), a2, a3);
            }
            return raw_syscall4(__NR_rt_sigprocmask, a0, a1, a2, a3);
        }
        case __NR_rt_sigsuspend: {
            if (a0 && a1 >= 8) {
                uint64_t copy = *reinterpret_cast<const uint64_t*>(a0);
                copy &= ~kSigBitSys;
                return raw_syscall2(__NR_rt_sigsuspend, reinterpret_cast<long>(&copy), a1);
            }
            return raw_syscall2(__NR_rt_sigsuspend, a0, a1);
        }
#ifdef __NR_seccomp
        case __NR_seccomp:
            return -ENOSYS;
#endif
#ifdef __NR_rseq
        case __NR_rseq:
            return -ENOSYS;
#endif
#ifdef __NR_vfork
        case __NR_vfork:
            // Convert vfork into COW fork so user-space execve never unmaps parent VMAs.
            return raw_syscall5(__NR_clone, SIGCHLD, 0, 0, 0, 0);
#endif
#ifdef __NR_clone3
        case __NR_clone3:
            // Force glibc/userspace fallback to clone(), preventing CLONE_CLEAR_SIGHAND
            // from wiping our SIGSYS handler and letting BPF filter flags directly.
            return -ENOSYS;
#endif
        case __NR_clone: {
            uint64_t flags = static_cast<uint64_t>(a0);
            uint64_t child_stack = static_cast<uint64_t>(a1);
            if ((flags & CLONE_THREAD) == 0 && (flags & (CLONE_VM | CLONE_VFORK)) != 0) {
                flags &= ~static_cast<uint64_t>(CLONE_VM | CLONE_VFORK | CLONE_SIGHAND);
                // Pass child_stack=0 to kernel clone so the child safely unwinds
                // plx_on_sigsys on its COW copy of the altstack, then restore child_stack
                // in ucontext before rt_sigreturn!
                long r = raw_syscall5(__NR_clone, static_cast<long>(flags), 0, a2, a3, a4);
                if (r == 0 && child_stack != 0) {
                    uc_set_sp(uc, child_stack);
                }
                return r;
            }
            return raw_syscall5(__NR_clone, a0, a1, a2, a3, a4);
        }
#ifdef __NR_inotify_add_watch
        case __NR_inotify_add_watch: {
            PathScratch scratch;
            if (!scratch) return -ENOMEM;
            auto& host = scratch[0];
            int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(a1), host, sizeof(host),
                                  !(a2 & IN_DONT_FOLLOW));
            if (rc < 0) return rc;
            return raw_syscall3(__NR_inotify_add_watch, a0, reinterpret_cast<long>(host), a2);
        }
#endif
        case __NR_prctl:
            if (a0 == PR_SET_SECCOMP) return -ENOSYS;
            if (a0 == PR_GET_SECCOMP) return 0;
            if (a0 == PR_SET_NO_NEW_PRIVS) return 0;
            return raw_syscall5(__NR_prctl, a0, a1, a2, a3, a4);

        // ---- SysV SHM ----
        case __NR_exit_group:
            publish_peer(false);
            sysvshm_detach_all();
            return raw_syscall1(__NR_exit_group, a0);
        case __NR_shmget: return sys_shmget(static_cast<int>(a0), static_cast<size_t>(a1), static_cast<int>(a2));
        case __NR_shmat: return sys_shmat(static_cast<int>(a0), reinterpret_cast<const void*>(a1), static_cast<int>(a2));
        case __NR_shmdt: return sys_shmdt(reinterpret_cast<const void*>(a0));
        case __NR_shmctl: return sys_shmctl(static_cast<int>(a0), static_cast<int>(a1), reinterpret_cast<void*>(a2));

        default:
            return raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
    }
}

}  // namespace

}  // namespace plx

extern "C" void plx_on_sigsys(int, siginfo_t* info, void* ucv) {
    auto* uc = static_cast<ucontext_t*>(ucv);
    // Android can already have a process-wide filter. Never retry a platform
    // denial from this SA_NODEFER handler: doing so recurses until SIGSEGV.
    if (info->si_code <= 0) return;
    bool ours = info->si_errno == plx::kDispatchTag;
    if (plx::g_state.verbose && plx::uc_nr(uc) != __NR_write) {
        char number[32];
        plx::rt_i64_to_dec(plx::uc_nr(uc), number, sizeof(number));
        plx::rt_log_line(STDERR_FILENO, ours ? "[plx] dispatch " : "[plx] platform denied ", number);
    }
    if (!ours) {
        plx::uc_set_ret(uc, -ENOSYS);
        return;
    }
    long ret = plx::dispatch_syscall(uc);
    if (ret != -0x7FFFFFFF) {
        plx::uc_set_ret(uc, ret);
    }
}
