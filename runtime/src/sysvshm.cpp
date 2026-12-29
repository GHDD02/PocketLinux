#include "sysvshm.hpp"

#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/stat.h>

#include "arch.hpp"
#include "rt_util.hpp"
#include "state.hpp"

namespace plx {

namespace {

// Track local mappings inside this process so shmdt can unmap cleanly.
struct LocalMap {
    void* addr;
    uint64_t size;
    int32_t shmid;
    int32_t pid;
};
constexpr size_t kMaxLocalMaps = 128;
LocalMap g_local_maps[kMaxLocalMaps];

void lock_table() {
    uint32_t expected = 0;
    while (!g_state.shm_table->lock.compare_exchange_weak(expected, 1, std::memory_order_acquire)) {
        expected = 0;
        raw_syscall6(__NR_futex,
                     reinterpret_cast<long>(&g_state.shm_table->lock),
                     FUTEX_WAIT, 1, 0, 0, 0);
    }
}

void unlock_table() {
    g_state.shm_table->lock.store(0, std::memory_order_release);
    raw_syscall6(__NR_futex,
                 reinterpret_cast<long>(&g_state.shm_table->lock),
                 FUTEX_WAKE, 1, 0, 0, 0);
}

void shm_file_path(int32_t shmid, char* out, size_t cap) {
    char num[24];
    rt_u64_to_dec(static_cast<uint64_t>(shmid), num, sizeof(num));
    out[0] = '\0';
    rt_str_append(out, cap, g_state.rootfs);
    rt_str_append(out, cap, "/dev/shm/.plx-sysv-");
    rt_str_append(out, cap, num);
}

int find_slot_by_id(int32_t shmid) {
    for (size_t i = 0; i < kMaxShmSlots; ++i) {
        if (g_state.shm_table->slots[i].used && g_state.shm_table->slots[i].shmid == shmid) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int find_slot_by_key(int32_t key) {
    if (key == IPC_PRIVATE) return -1;
    for (size_t i = 0; i < kMaxShmSlots; ++i) {
        if (g_state.shm_table->slots[i].used &&
            !g_state.shm_table->slots[i].marked_rm &&
            g_state.shm_table->slots[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int find_free_slot() {
    for (size_t i = 0; i < kMaxShmSlots; ++i) {
        if (!g_state.shm_table->slots[i].used) return static_cast<int>(i);
    }
    return -1;
}

void ensure_dev_shm() {
    char p[kMaxPath];
    p[0] = '\0';
    rt_str_append(p, sizeof(p), g_state.rootfs);
    rt_str_append(p, sizeof(p), "/dev");
    raw_syscall3(__NR_mkdirat, AT_FDCWD, reinterpret_cast<long>(p), 0755);
    rt_str_append(p, sizeof(p), "/shm");
    raw_syscall3(__NR_mkdirat, AT_FDCWD, reinterpret_cast<long>(p), 0777);
}

}  // namespace

bool sysvshm_init(int fd) {
    if (g_state.rootfs_len + sizeof("/dev/shm/.plx-sysv-2147483647") > kMaxPath) return false;
    if (fd >= 0) {
        KernelStat st{};
        if (raw_syscall2(__NR_fstat, fd, reinterpret_cast<long>(&st)) < 0 ||
            !S_ISREG(st.st_mode) || st.st_size != sizeof(ShmTable)) return false;
    }
    ensure_dev_shm();
    uint64_t sz = rt_align_up(sizeof(ShmTable), g_state.page_size ? g_state.page_size : 4096);
    long addr = raw_syscall6(__NR_mmap, 0, static_cast<long>(sz), PROT_READ | PROT_WRITE,
                             MAP_SHARED | (fd < 0 ? MAP_ANONYMOUS : 0), fd, 0);
    if (addr < 0 && addr > -4096) return false;
    g_state.shm_table = reinterpret_cast<ShmTable*>(addr);
    g_state.shm_table_size = sz;
    rt_memset(g_local_maps, 0, sizeof(g_local_maps));
    return true;
}

// Every ELF in the same virtual desktop runs under one host binary. Keep
// the guest filename available to the compositor for desktop file matching.
void set_peer_image(uint32_t pid, const char* path) {
    if (!g_state.shm_table || !pid) return;
    auto& slot = g_state.shm_table->images[pid % kPeerSlots];
    if (slot.busy.exchange(1, std::memory_order_acquire)) return;
    if (path || slot.pid == pid) {
        slot.pid = path && *path == '/' && rt_str_copy(slot.path, sizeof(slot.path), path) ? pid : 0;
    }
    slot.busy.store(0, std::memory_order_release);
}

bool get_peer_image(uint32_t pid, char* out, size_t capacity) {
    if (!g_state.shm_table || !pid) return false;
    auto& slot = g_state.shm_table->images[pid % kPeerSlots];
    if (slot.busy.exchange(1, std::memory_order_acquire)) return false;
    bool ok = slot.pid == pid && slot.path[sizeof(slot.path) - 1] == 0 &&
              rt_str_copy(out, capacity, slot.path);
    slot.busy.store(0, std::memory_order_release);
    return ok;
}

long sys_shmget(int key, size_t size, int shmflg) {
    if (!g_state.shm_table) return -ENOSYS;
    lock_table();

    int idx = find_slot_by_key(key);
    if (idx >= 0) {
        if ((shmflg & IPC_CREAT) && (shmflg & IPC_EXCL)) {
            unlock_table();
            return -EEXIST;
        }
        if (size > g_state.shm_table->slots[idx].size) {
            unlock_table();
            return -EINVAL;
        }
        int id = g_state.shm_table->slots[idx].shmid;
        unlock_table();
        return id;
    }

    if (key != IPC_PRIVATE && !(shmflg & IPC_CREAT)) {
        unlock_table();
        return -ENOENT;
    }
    if (size == 0 || size > INT64_MAX - g_state.page_size) {
        unlock_table();
        return -EINVAL;
    }

    idx = find_free_slot();
    if (idx < 0) {
        unlock_table();
        return -ENOSPC;
    }

    uint64_t aligned = rt_align_up(size, g_state.page_size);
    ensure_dev_shm();
    char path[kMaxPath];
    int32_t shmid;
    long fd;
    // Independent sessions can use the same rootfs. Never truncate an existing segment.
    do {
        auto& next = g_state.shm_table->next_id;
        next = (next == INT32_MAX || next < 0) ? 1 : next + 1;
        shmid = next;
        shm_file_path(shmid, path, sizeof(path));
        fd = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(path),
                          O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
    } while (fd == -EEXIST);
    if (fd < 0) {
        unlock_table();
        return fd;
    }
    // Access to the backing file is independent of the guest's current umask.
    long tr = raw_syscall2(__NR_fchmod, fd, 0600);
    if (tr == 0) tr = raw_syscall2(__NR_ftruncate, fd, static_cast<long>(aligned));
    raw_syscall1(__NR_close, fd);
    if (tr < 0) {
        raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(path), 0);
        unlock_table();
        return tr;
    }

    ShmSlot& s = g_state.shm_table->slots[idx];
    s.used = 1;
    s.key = key;
    s.shmid = shmid;
    s.mode = static_cast<uint32_t>(shmflg & 0777);
    s.uid = s.cuid = g_state.veuid;
    s.gid = s.cgid = g_state.vegid;
    s.cpid = static_cast<int32_t>(raw_syscall0(__NR_getpid));
    s.lpid = 0;
    s.marked_rm = 0;
    s.nattch = 0;
    s.size = size;  // IPC_STAT reports the requested bytes, not mmap alignment.

    unlock_table();
    return shmid;
}

long sys_shmat(int shmid, const void* shmaddr, int shmflg) {
    if (!g_state.shm_table) return -ENOSYS;
    lock_table();
    int idx = find_slot_by_id(shmid);
    if (idx < 0) {
        unlock_table();
        return -EINVAL;
    }
    ShmSlot& s = g_state.shm_table->slots[idx];
    uint64_t sz = rt_align_up(s.size, g_state.page_size);
    size_t slot = 0;
    while (slot < kMaxLocalMaps && g_local_maps[slot].addr) ++slot;
    if (slot == kMaxLocalMaps) {
        unlock_table();
        return -ENOMEM;
    }
    uintptr_t requested = reinterpret_cast<uintptr_t>(shmaddr);
    if (shmflg & SHM_RND) requested = rt_align_down(requested, g_state.page_size);
    if ((requested % g_state.page_size) || (shmflg & SHM_REMAP)) {
        unlock_table();
        return -EINVAL;
    }
    char path[kMaxPath];
    shm_file_path(shmid, path, sizeof(path));
    int oflags = (shmflg & SHM_RDONLY) ? O_RDONLY : O_RDWR;
    long fd = raw_syscall4(__NR_openat, AT_FDCWD, reinterpret_cast<long>(path), oflags | O_CLOEXEC | O_NOFOLLOW, 0);
    if (fd < 0) {
        unlock_table();
        return fd;
    }
    int prot = PROT_READ | ((shmflg & SHM_RDONLY) ? 0 : PROT_WRITE);
    // shmat without SHM_REMAP must never replace a mapping at an occupied address.
    long addr = raw_syscall6(__NR_mmap, static_cast<long>(requested), static_cast<long>(sz),
                             prot, MAP_SHARED, fd, 0);
    raw_syscall1(__NR_close, fd);
    if (addr < 0 && addr > -4096) {
        unlock_table();
        return addr;
    }
    if (requested && static_cast<uintptr_t>(addr) != requested) {
        raw_syscall2(__NR_munmap, addr, static_cast<long>(sz));
        unlock_table();
        return -EINVAL;
    }
    s.nattch++;
    s.lpid = static_cast<int32_t>(raw_syscall0(__NR_getpid));
    g_local_maps[slot] = {reinterpret_cast<void*>(addr), sz, shmid, s.lpid};
    unlock_table();
    return addr;
}

long sys_shmdt(const void* shmaddr) {
    if (!shmaddr) return -EINVAL;
    if (!g_state.shm_table) return -ENOSYS;
    lock_table();
    int found = -1;
    for (size_t i = 0; i < kMaxLocalMaps; ++i) {
        if (g_local_maps[i].addr == shmaddr) {
            found = static_cast<int>(i);
            break;
        }
    }
    if (found < 0) {
        unlock_table();
        return -EINVAL;
    }
    uint64_t sz = g_local_maps[found].size;
    int32_t shmid = g_local_maps[found].shmid;
    int32_t pid = static_cast<int32_t>(raw_syscall0(__NR_getpid));
    bool inherited = g_local_maps[found].pid != pid;
    long rc = raw_syscall2(__NR_munmap, reinterpret_cast<long>(shmaddr), static_cast<long>(sz));
    if (rc < 0) {
        unlock_table();
        return rc;
    }
    g_local_maps[found] = {};

    int idx = find_slot_by_id(shmid);
    if (idx >= 0) {
        ShmSlot& s = g_state.shm_table->slots[idx];
        // An inherited mapping is a copy of the fork parent's local record.
        if (!inherited && s.nattch > 0) s.nattch--;
        s.lpid = pid;
        if (s.marked_rm && s.nattch == 0) {
            char path[kMaxPath];
            shm_file_path(shmid, path, sizeof(path));
            raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(path), 0);
            s.used = 0;
        }
    }
    unlock_table();
    return 0;
}

void sysvshm_detach_all() {
    // Drop local records before the ELF loader recycles these virtual addresses.
    for (const auto& map : g_local_maps) {
        if (map.addr) sys_shmdt(map.addr);
    }
}

long sys_shmctl(int shmid, int cmd, void* buf) {
    if (!g_state.shm_table) return -ENOSYS;
    lock_table();
    int idx = find_slot_by_id(shmid);
    if (idx < 0) {
        unlock_table();
        return -EINVAL;
    }
    ShmSlot& s = g_state.shm_table->slots[idx];
    switch (cmd & 0xFF) {
        case IPC_RMID: {
            s.marked_rm = 1;
            s.key = IPC_PRIVATE;
            if (s.nattch == 0) {
                char path[kMaxPath];
                shm_file_path(shmid, path, sizeof(path));
                raw_syscall3(__NR_unlinkat, AT_FDCWD, reinterpret_cast<long>(path), 0);
                s.used = 0;
            }
            unlock_table();
            return 0;
        }
        case IPC_STAT: {
            if (!buf) {
                unlock_table();
                return -EFAULT;
            }
            auto* ds = static_cast<struct shmid_ds*>(buf);
            rt_memset(ds, 0, sizeof(*ds));
            ds->shm_perm.__key = s.key;
            ds->shm_perm.uid = s.uid;
            ds->shm_perm.gid = s.gid;
            ds->shm_perm.cuid = s.cuid;
            ds->shm_perm.cgid = s.cgid;
            constexpr unsigned dest = 01000;  // Linux SHM_DEST (missing in some NDK headers).
            ds->shm_perm.mode = static_cast<unsigned short>(s.mode | (s.marked_rm ? dest : 0));
            ds->shm_cpid = s.cpid;
            ds->shm_lpid = s.lpid;
            ds->shm_segsz = s.size;
            ds->shm_nattch = s.nattch;
            unlock_table();
            return 0;
        }
        case IPC_SET: {
            if (!buf) {
                unlock_table();
                return -EFAULT;
            }
            auto* ds = static_cast<const struct shmid_ds*>(buf);
            s.uid = ds->shm_perm.uid;
            s.gid = ds->shm_perm.gid;
            s.mode = ds->shm_perm.mode & 0777;
            unlock_table();
            return 0;
        }
        default:
            unlock_table();
            return -EINVAL;
    }
}

}  // namespace plx
