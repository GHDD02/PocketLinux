#include "fakeroot.hpp"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "arch.hpp"
#include "path.hpp"
#include "path_scratch.hpp"
#include "rt_util.hpp"
#include "state.hpp"

namespace plx {

namespace {

void proc_fd(int fd, char (&path)[64]) {
    char num[24];
    rt_u64_to_dec(static_cast<uint64_t>(fd), num, sizeof(num));
    rt_str_copy(path, sizeof(path), "/proc/self/fd/");
    rt_str_append(path, sizeof(path), num);
}

bool private_fd(int fd) {
    if (fd < 0) return false;
    char link[64], target[kMaxPath];
    proc_fd(fd, link);
    long n = raw_syscall4(__NR_readlinkat, AT_FDCWD, reinterpret_cast<long>(link),
                          reinterpret_cast<long>(target), sizeof(target) - 1);
    if (n <= 0) return false;
    target[n] = '\0';
    return is_inside_rootfs(target);
}

bool read_xattr(const char* host_path, int fd, bool nofollow, PlxStatXattr& out) {
    long r;
    if (host_path) {
        if (!is_inside_rootfs(host_path)) return false;
        r = raw_syscall4(nofollow ? __NR_lgetxattr : __NR_getxattr,
                         reinterpret_cast<long>(host_path),
                         reinterpret_cast<long>(kPlxStatXattr),
                         reinterpret_cast<long>(&out),
                         sizeof(out));
    } else if (fd >= 0) {
        r = raw_syscall4(__NR_fgetxattr,
                         fd,
                         reinterpret_cast<long>(kPlxStatXattr),
                         reinterpret_cast<long>(&out),
                         sizeof(out));
        // O_PATH descriptors support stat but reject fgetxattr with EBADF.
        if (r == -EBADF) {
            char link[64];
            proc_fd(fd, link);
            r = raw_syscall4(__NR_getxattr, reinterpret_cast<long>(link),
                             reinterpret_cast<long>(kPlxStatXattr), reinterpret_cast<long>(&out), sizeof(out));
        }
    } else {
        return false;
    }
    return r == static_cast<long>(sizeof(out)) && out.magic == kPlxStatMagic;
}

long write_xattr(const char* host_path, int fd, bool nofollow, const PlxStatXattr& in) {
    if (host_path) {
        if (!is_inside_rootfs(host_path)) return 0;
        return raw_syscall5(nofollow ? __NR_lsetxattr : __NR_setxattr,
                            reinterpret_cast<long>(host_path),
                            reinterpret_cast<long>(kPlxStatXattr),
                            reinterpret_cast<long>(&in),
                            sizeof(in),
                            0);
    }
    if (fd >= 0) {
        return raw_syscall5(__NR_fsetxattr,
                            fd,
                            reinterpret_cast<long>(kPlxStatXattr),
                            reinterpret_cast<long>(&in),
                            sizeof(in),
                            0);
    }
    return -EBADF;
}

bool get_base_stat(const char* host_path, int fd, bool nofollow, KernelStat& st) {
    if (host_path) {
        int flags = nofollow ? AT_SYMLINK_NOFOLLOW : 0;
        return raw_syscall4(__NR_newfstatat, AT_FDCWD, reinterpret_cast<long>(host_path),
                            reinterpret_cast<long>(&st), flags) == 0;
    }
    return raw_syscall2(__NR_fstat, fd, reinterpret_cast<long>(&st)) == 0;
}

uint32_t safe_host_mode(uint32_t real_mode, uint32_t req_mode) {
    uint32_t perm = req_mode & 0777u;
    if (S_ISDIR(real_mode)) return perm | 0700u;
    return perm | 0600u;
}

void ignore_enotsup(long& r) {
    if (r == -ENOTSUP || r == -EOPNOTSUPP || r == -EACCES || r == -EPERM) r = 0;
}

// Host files must stay writable by the app. Keep the requested guest permissions
// and effective IDs on the new inode, including when a package creates a read-only file.
long record_creation(const char* path, int fd, uint32_t type, uint32_t mode) {
    PlxStatXattr x{kPlxStatMagic, g_state.veuid, g_state.vegid, type | mode};
    long r = write_xattr(path, fd, path != nullptr, x);
    ignore_enotsup(r);
    return r;
}

uint32_t creation_mode(uint32_t mode) {
    return (mode & 07777u) & ~g_state.creation_mask.load(std::memory_order_relaxed);
}

// listxattr returns NUL-separated names. Applications often query the size first,
// then allocate exactly that much. Both calls must exclude our private metadata.
long list_guest_xattrs(long nr, long target, char* out, size_t capacity) {
    char small[512];
    constexpr size_t limit = 65536;  // XATTR_LIST_MAX
    char* names = small;
    long n = raw_syscall3(nr, target, reinterpret_cast<long>(names), sizeof(small));
    if (n == -ERANGE) {
        long mem = raw_syscall6(__NR_mmap, 0, limit, PROT_READ | PROT_WRITE,
                                MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        if (mem < 0 && mem > -4096) return mem;
        names = reinterpret_cast<char*>(mem);
        n = raw_syscall3(nr, target, mem, limit);
    }
    if (n > 0) {
        for (long offset = 0; offset < n;) {
            long length = static_cast<long>(rt_strlen(names + offset)) + 1;
            if (rt_strcmp(names + offset, kPlxStatXattr) == 0) {
                n -= length;
                rt_memmove(names + offset, names + offset + length, n - offset);
                break;
            }
            offset += length;
        }
        if (capacity && n > 0) {
            if (static_cast<size_t>(n) > capacity) n = -ERANGE;
            else if (!out) n = -EFAULT;
            else rt_memcpy(out, names, n);
        }
    }
    if (names != small) raw_syscall2(__NR_munmap, reinterpret_cast<long>(names), limit);
    return n;
}

}  // namespace

// Some Android app data filesystems disallow hard links. dpkg uses
// links as snapshots just before replacing a file. Only in those cases
// can a copy preserve rollback semantics. Never emulate ordinary links.
long link_or_backup(const char* from, const char* to, int flags) {
    long rc = raw_syscall5(__NR_linkat, AT_FDCWD, reinterpret_cast<long>(from),
                           AT_FDCWD, reinterpret_cast<long>(to), flags);
    if ((rc != -EACCES && rc != -EPERM) || flags || !g_state.fakeroot ||
        rt_strcmp(g_state.exe_vpath, "/usr/bin/dpkg") ||
        !is_inside_rootfs(from) || !is_inside_rootfs(to)) return rc;
    size_t n = rt_strlen(from);
    if (rt_strncmp(from, to, n)) return rc;
    const char* suffix = to + n;
    bool db = !rt_strncmp(from + g_state.rootfs_len, "/var/lib/dpkg/", 14) &&
              !rt_strcmp(suffix, "-old");
    if (!db && rt_strcmp(suffix, ".dpkg-tmp") && rt_strcmp(suffix, ".dpkg-old")) return rc;

    char tid[24];
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& tmp = scratch[0];
    rt_u64_to_dec(raw_syscall0(__NR_gettid), tid, sizeof(tid));
    if (!rt_str_copy(tmp, sizeof(tmp), to) || !rt_str_append(tmp, sizeof(tmp), ".plx-") ||
        !rt_str_append(tmp, sizeof(tmp), tid)) return -ENAMETOOLONG;
    long in = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(from),
                           O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0);
    if (in < 0) return in;
    KernelStat st{};
    if (!get_base_stat(nullptr, in, false, st) || !S_ISREG(st.st_mode)) {
        raw_syscall1(__NR_close, in);
        return rc;
    }
    long out = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(tmp),
                            O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (out < 0) {
        raw_syscall1(__NR_close, in);
        return out;
    }
    rc = 0;
    for (long left = st.st_size; left > 0;) {
        long sent = raw_syscall4(__NR_sendfile, out, in, 0, left);
        if (sent == -EINTR) continue;
        if (sent <= 0) { rc = sent ? sent : -EIO; break; }
        left -= sent;
    }
    PlxStatXattr metadata{};
    if (!rc && read_xattr(nullptr, in, false, metadata))
        rc = write_xattr(nullptr, out, false, metadata);
    if (!rc) rc = raw_syscall2(__NR_fchmod, out, safe_host_mode(st.st_mode, st.st_mode));
    if (!rc) rc = raw_syscall1(__NR_fsync, out);
    raw_syscall1(__NR_close, in);
    long closed = raw_syscall1(__NR_close, out);
    if (!rc) rc = closed;
    if (!rc) rc = raw_syscall5(__NR_renameat2, AT_FDCWD, reinterpret_cast<long>(tmp),
                                AT_FDCWD, reinterpret_cast<long>(to), RENAME_NOREPLACE);
    if (rc) raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(tmp), 0);
    return rc;
}

long sys_xattr(long nr, long target, long arg1, long arg2, long arg3, long arg4) {
    bool by_fd = nr == __NR_fsetxattr || nr == __NR_fgetxattr ||
                 nr == __NR_flistxattr || nr == __NR_fremovexattr;
    bool list = nr == __NR_listxattr || nr == __NR_llistxattr || nr == __NR_flistxattr;
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    bool priv;
    if (by_fd) {
        priv = private_fd(static_cast<int>(target));
    } else {
        bool nofollow = nr == __NR_lsetxattr || nr == __NR_lgetxattr ||
                        nr == __NR_llistxattr || nr == __NR_lremovexattr;
        int rc = resolve_path(AT_FDCWD, reinterpret_cast<const char*>(target), host, sizeof(host), !nofollow);
        if (rc < 0) return rc;
        target = reinterpret_cast<long>(host);
        priv = is_inside_rootfs(host);
    }
    if (priv && g_state.fakeroot) {
        if (list) return list_guest_xattrs(nr, target, reinterpret_cast<char*>(arg1), static_cast<size_t>(arg2));
        if (arg1 && rt_strcmp(reinterpret_cast<const char*>(arg1), kPlxStatXattr) == 0) {
            bool set = nr == __NR_setxattr || nr == __NR_lsetxattr || nr == __NR_fsetxattr;
            return set ? -EPERM : -ENODATA;
        }
    }
    return raw_syscall5(nr, target, arg1, arg2, arg3, arg4);
}

long fakeroot_open(const char* host, int flags, uint32_t requested) {
    uint32_t mode = creation_mode(requested);
    uint32_t physical = safe_host_mode(S_IFREG, mode);
    bool temporary = (flags & O_TMPFILE) == O_TMPFILE;
#ifdef __ANDROID__
    // App storage permits anonymous opens but forbids linking the inode to
    // a name. Let Qt use its named temporary file + rename fallback. O_EXCL
    // explicitly requests a file that cannot be linked, so keep that case.
    if (temporary && !(flags & O_EXCL)) return -EOPNOTSUPP;
#endif
    // A successful O_CREAT alone does not say whether we created the inode.
    // Never change metadata when reopening an existing file, even with O_TRUNC.
    int first = temporary ? flags : (flags | O_EXCL);
    long fd = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(host), first, physical);
    if (fd == -EEXIST && !temporary && !(flags & O_EXCL))
        return raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(host), flags & ~O_CREAT, 0);
    if (fd < 0) return fd;
    if (g_state.creation_mask.load(std::memory_order_relaxed) & 0600)
        raw_syscall2(__NR_fchmod, fd, physical);
    long rc = record_creation(nullptr, static_cast<int>(fd), S_IFREG, mode);
    if (rc < 0) {
        raw_syscall1(__NR_close, fd);
        return rc;
    }
    return fd;
}

long fakeroot_mkdir(const char* host, uint32_t requested) {
    uint32_t mode = creation_mode(requested);
    uint32_t physical = safe_host_mode(S_IFDIR, mode);
    long r = raw_syscall3(__NR_mkdirat, AT_FDCWD, reinterpret_cast<long>(host), physical);
    if (r < 0) return r;
    if (g_state.creation_mask.load(std::memory_order_relaxed) & 0700)
        raw_syscall3(__NR_fchmodat, AT_FDCWD, reinterpret_cast<long>(host), physical);
    return record_creation(host, -1, S_IFDIR, mode);
}

void fakeroot_patch_kstat(const char* host_path, int fd, bool is_lstat, KernelStat* st) {
    if (!g_state.fakeroot || !st) return;
    if (host_path ? !is_inside_rootfs(host_path) : !private_fd(fd)) return;

    PlxStatXattr x{};
    if (read_xattr(host_path, fd, is_lstat, x)) {
        st->st_uid = x.uid;
        st->st_gid = x.gid;
        if (x.mode != 0) st->st_mode = x.mode;
    } else {
        st->st_uid = 0;
        st->st_gid = 0;
    }
}

void fakeroot_patch_statx(const char* host_path, int fd, bool nofollow, KernelStatx* stx) {
    if (!g_state.fakeroot || !stx) return;
    if (host_path ? !is_inside_rootfs(host_path) : !private_fd(fd)) return;

    PlxStatXattr x{};
    if (read_xattr(host_path, fd, nofollow, x)) {
        stx->stx_uid = x.uid;
        stx->stx_gid = x.gid;
        if (x.mode != 0) stx->stx_mode = static_cast<uint16_t>(x.mode);
    } else {
        stx->stx_uid = 0;
        stx->stx_gid = 0;
    }
}

long sys_fakeroot_fchmodat(int dirfd, const char* guest_path, uint32_t mode, int flags) {
    if (flags & ~(AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW)) return -EINVAL;
    if ((flags & AT_EMPTY_PATH) && guest_path && !*guest_path) {
        if (dirfd == AT_FDCWD) guest_path = ".";
        else return sys_fakeroot_fchmod(dirfd, mode, true);
    }
    bool nofollow = (flags & AT_SYMLINK_NOFOLLOW) != 0;
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    bool pass = false;
    int rc = resolve_path(dirfd, guest_path, host, sizeof(host), !nofollow, &pass);
    if (rc < 0) return rc;
    if (!g_state.fakeroot || pass) {
        return raw_syscall3(__NR_fchmodat, AT_FDCWD, reinterpret_cast<long>(host), mode & 07777u);
    }

    KernelStat st{};
    if (!get_base_stat(host, -1, nofollow, st)) return -ENOENT;
    PlxStatXattr x{};
    if (!read_xattr(host, -1, nofollow, x)) {
        x.magic = kPlxStatMagic;
        x.uid = 0;
        x.gid = 0;
        x.mode = st.st_mode;
    }
    uint32_t ftype = (x.mode ? x.mode : st.st_mode) & S_IFMT;
    x.mode = ftype | (mode & 07777u);
    long r = write_xattr(host, -1, nofollow, x);
    ignore_enotsup(r);
    if (!nofollow && !S_ISLNK(st.st_mode)) {
        raw_syscall3(__NR_fchmodat, AT_FDCWD, reinterpret_cast<long>(host), safe_host_mode(st.st_mode, mode));
    }
    return r < 0 ? r : 0;
}

long sys_fakeroot_fchmod(int fd, uint32_t mode, bool empty_path) {
    if (!g_state.fakeroot || !private_fd(fd)) return raw_syscall2(__NR_fchmod, fd, mode & 07777u);
    KernelStat st{};
    if (!get_base_stat(nullptr, fd, false, st)) return -EBADF;
    PlxStatXattr x{};
    if (!read_xattr(nullptr, fd, false, x)) {
        x.magic = kPlxStatMagic;
        x.uid = 0;
        x.gid = 0;
        x.mode = st.st_mode;
    }
    uint32_t ftype = (x.mode ? x.mode : st.st_mode) & S_IFMT;
    x.mode = ftype | (mode & 07777u);
    long r = write_xattr(nullptr, fd, false, x);
    uint32_t physical = safe_host_mode(st.st_mode, mode);
    if (r == -EBADF && empty_path && !S_ISLNK(st.st_mode)) {
        // fchmodat2 accepts O_PATH descriptors, unlike plain fchmod.
        char link[64];
        proc_fd(fd, link);
        r = raw_syscall5(__NR_setxattr, reinterpret_cast<long>(link),
                         reinterpret_cast<long>(kPlxStatXattr), reinterpret_cast<long>(&x), sizeof(x), 0);
        raw_syscall3(__NR_fchmodat, AT_FDCWD, reinterpret_cast<long>(link), physical);
    } else {
        raw_syscall2(__NR_fchmod, fd, physical);
    }
    ignore_enotsup(r);
    return r < 0 ? r : 0;
}

long sys_fakeroot_fchownat(int dirfd, const char* guest_path, uint32_t uid, uint32_t gid, int flags) {
    if ((flags & AT_EMPTY_PATH) && guest_path && !*guest_path) {
        if (dirfd == AT_FDCWD) guest_path = ".";
        else return sys_fakeroot_fchown(dirfd, uid, gid, true);
    }
    bool nofollow = (flags & AT_SYMLINK_NOFOLLOW) != 0;
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    bool pass = false;
    int rc = resolve_path(dirfd, guest_path, host, sizeof(host), !nofollow, &pass);
    if (rc < 0) return rc;
    if (!g_state.fakeroot || pass) return 0;

    KernelStat st{};
    if (!get_base_stat(host, -1, nofollow, st)) return -ENOENT;
    PlxStatXattr x{};
    if (!read_xattr(host, -1, nofollow, x)) {
        x.magic = kPlxStatMagic;
        x.uid = 0;
        x.gid = 0;
        x.mode = st.st_mode;
    }
    if (uid != 0xFFFFFFFFu) x.uid = uid;
    if (gid != 0xFFFFFFFFu) x.gid = gid;
    long r = write_xattr(host, -1, nofollow, x);
    ignore_enotsup(r);
    return r < 0 ? r : 0;
}

long sys_fakeroot_fchown(int fd, uint32_t uid, uint32_t gid, bool empty_path) {
    if (!g_state.fakeroot) return 0;
    KernelStat st{};
    if (!get_base_stat(nullptr, fd, false, st)) return -EBADF;
    if (!private_fd(fd)) return 0;
    PlxStatXattr x{};
    if (!read_xattr(nullptr, fd, false, x)) {
        x.magic = kPlxStatMagic;
        x.uid = 0;
        x.gid = 0;
        x.mode = st.st_mode;
    }
    if (uid != 0xFFFFFFFFu) x.uid = uid;
    if (gid != 0xFFFFFFFFu) x.gid = gid;
    long r = write_xattr(nullptr, fd, false, x);
    if (r == -EBADF && empty_path && !S_ISLNK(st.st_mode)) {
        char link[64];
        proc_fd(fd, link);
        r = raw_syscall5(__NR_setxattr, reinterpret_cast<long>(link),
                         reinterpret_cast<long>(kPlxStatXattr), reinterpret_cast<long>(&x), sizeof(x), 0);
    }
    ignore_enotsup(r);
    return r < 0 ? r : 0;
}

long sys_fakeroot_mknodat(int dirfd, const char* guest_path, uint32_t mode, uint64_t dev) {
    PathScratch scratch;
    if (!scratch) return -ENOMEM;
    auto& host = scratch[0];
    bool pass = false;
    int rc = resolve_path(dirfd, guest_path, host, sizeof(host), false, &pass);
    if (rc < 0) return rc;
    uint32_t ftype = mode & S_IFMT;
    if (ftype == 0) ftype = S_IFREG;

    if (ftype == S_IFIFO || !g_state.fakeroot || pass) {
        return raw_syscall4(__NR_mknodat, AT_FDCWD, reinterpret_cast<long>(host), mode, static_cast<long>(dev));
    }

    // For character/block devices (disallowed without root), create a placeholder regular file
    // and record the requested S_IFMT | perm in user.plx.stat so dpkg unpack succeeds.
    long fd = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(host),
                           O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, safe_host_mode(S_IFREG, mode));
    if (fd < 0) return fd;
    PlxStatXattr x{kPlxStatMagic, g_state.veuid, g_state.vegid, ftype | creation_mode(mode)};
    long xr = write_xattr(nullptr, static_cast<int>(fd), false, x);
    ignore_enotsup(xr);
    raw_syscall1(__NR_close, fd);
    return xr < 0 ? xr : 0;
}

long sys_fakeroot_id(long nr, ucontext_t* uc) {
    if (!g_state.fakeroot) {
        return raw_syscall3(nr, uc_arg(uc, 0), uc_arg(uc, 1), uc_arg(uc, 2));
    }
    switch (nr) {
        case __NR_getuid: return static_cast<long>(g_state.vuid);
        case __NR_geteuid: return static_cast<long>(g_state.veuid);
        case __NR_getgid: return static_cast<long>(g_state.vgid);
        case __NR_getegid: return static_cast<long>(g_state.vegid);
        case __NR_getresuid: {
            auto* ruid = reinterpret_cast<uint32_t*>(uc_arg(uc, 0));
            auto* euid = reinterpret_cast<uint32_t*>(uc_arg(uc, 1));
            auto* suid = reinterpret_cast<uint32_t*>(uc_arg(uc, 2));
            if (ruid) *ruid = g_state.vuid;
            if (euid) *euid = g_state.veuid;
            if (suid) *suid = g_state.vsuid;
            return 0;
        }
        case __NR_getresgid: {
            auto* rgid = reinterpret_cast<uint32_t*>(uc_arg(uc, 0));
            auto* egid = reinterpret_cast<uint32_t*>(uc_arg(uc, 1));
            auto* sgid = reinterpret_cast<uint32_t*>(uc_arg(uc, 2));
            if (rgid) *rgid = g_state.vgid;
            if (egid) *egid = g_state.vegid;
            if (sgid) *sgid = g_state.vsgid;
            return 0;
        }
        case __NR_setuid: {
            uint32_t u = static_cast<uint32_t>(uc_arg(uc, 0));
            g_state.vuid = g_state.veuid = g_state.vsuid = u;
            return 0;
        }
        case __NR_setgid: {
            uint32_t g = static_cast<uint32_t>(uc_arg(uc, 0));
            g_state.vgid = g_state.vegid = g_state.vsgid = g;
            return 0;
        }
        case __NR_setreuid: {
            uint32_t r = static_cast<uint32_t>(uc_arg(uc, 0));
            uint32_t e = static_cast<uint32_t>(uc_arg(uc, 1));
            if (r != 0xFFFFFFFFu) g_state.vuid = r;
            if (e != 0xFFFFFFFFu) g_state.veuid = e;
            return 0;
        }
        case __NR_setregid: {
            uint32_t r = static_cast<uint32_t>(uc_arg(uc, 0));
            uint32_t e = static_cast<uint32_t>(uc_arg(uc, 1));
            if (r != 0xFFFFFFFFu) g_state.vgid = r;
            if (e != 0xFFFFFFFFu) g_state.vegid = e;
            return 0;
        }
        case __NR_setresuid: {
            uint32_t r = static_cast<uint32_t>(uc_arg(uc, 0));
            uint32_t e = static_cast<uint32_t>(uc_arg(uc, 1));
            uint32_t s = static_cast<uint32_t>(uc_arg(uc, 2));
            if (r != 0xFFFFFFFFu) g_state.vuid = r;
            if (e != 0xFFFFFFFFu) g_state.veuid = e;
            if (s != 0xFFFFFFFFu) g_state.vsuid = s;
            return 0;
        }
        case __NR_setresgid: {
            uint32_t r = static_cast<uint32_t>(uc_arg(uc, 0));
            uint32_t e = static_cast<uint32_t>(uc_arg(uc, 1));
            uint32_t s = static_cast<uint32_t>(uc_arg(uc, 2));
            if (r != 0xFFFFFFFFu) g_state.vgid = r;
            if (e != 0xFFFFFFFFu) g_state.vegid = e;
            if (s != 0xFFFFFFFFu) g_state.vsgid = s;
            return 0;
        }
        case __NR_setgroups: {
            size_t n = static_cast<size_t>(uc_arg(uc, 0));
            auto* list = reinterpret_cast<const uint32_t*>(uc_arg(uc, 1));
            if (n > 32) n = 32;
            for (size_t i = 0; i < n; ++i) g_state.groups[i] = list ? list[i] : 0;
            g_state.ngroups = static_cast<uint32_t>(n);
            return 0;
        }
        case __NR_getgroups: {
            int size = static_cast<int>(uc_arg(uc, 0));
            auto* list = reinterpret_cast<uint32_t*>(uc_arg(uc, 1));
            if (size == 0) return static_cast<long>(g_state.ngroups);
            if (size < static_cast<int>(g_state.ngroups)) return -EINVAL;
            if (list) {
                for (uint32_t i = 0; i < g_state.ngroups; ++i) list[i] = g_state.groups[i];
            }
            return static_cast<long>(g_state.ngroups);
        }
        case __NR_capget: {
            auto* hdr = reinterpret_cast<uint32_t*>(uc_arg(uc, 0));
            auto* data = reinterpret_cast<uint32_t*>(uc_arg(uc, 1));
            if (hdr && data) {
                // Report full capability set for fakeroot (2 words for v3).
                int words = (hdr[0] == 0x19980330u) ? 1 : 2;
                for (int i = 0; i < words; ++i) {
                    data[i * 3 + 0] = 0xFFFFFFFFu;
                    data[i * 3 + 1] = 0xFFFFFFFFu;
                    data[i * 3 + 2] = 0;
                }
            }
            return 0;
        }
        case __NR_capset: return 0;
        default: return -ENOSYS;
    }
}

}  // namespace plx
