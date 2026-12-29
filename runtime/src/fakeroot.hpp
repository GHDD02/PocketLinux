#pragma once

#include <stdint.h>

#include "arch.hpp"

namespace plx {

constexpr uint32_t kPlxStatMagic = 0x504C5853u;  // "PLXS"
constexpr const char* kPlxStatXattr = "user.plx.stat";

struct PlxStatXattr {
    uint32_t magic;
    uint32_t uid;
    uint32_t gid;
    uint32_t mode;
};

long link_or_backup(const char* from, const char* to, int flags);

// These take resolved, private rootfs paths only.
long fakeroot_open(const char* host, int flags, uint32_t mode);
long fakeroot_mkdir(const char* host, uint32_t mode);

void fakeroot_patch_kstat(const char* host_path, int fd, bool is_lstat, KernelStat* st);
void fakeroot_patch_statx(const char* host_path, int fd, bool nofollow, KernelStatx* stx);

long sys_fakeroot_fchmodat(int dirfd, const char* guest_path, uint32_t mode, int flags);
long sys_fakeroot_fchmod(int fd, uint32_t mode, bool empty_path = false);
long sys_fakeroot_fchownat(int dirfd, const char* guest_path, uint32_t uid, uint32_t gid, int flags);
long sys_fakeroot_fchown(int fd, uint32_t uid, uint32_t gid, bool empty_path = false);
long sys_fakeroot_mknodat(int dirfd, const char* guest_path, uint32_t mode, uint64_t dev);

long sys_xattr(long nr, long target, long arg1, long arg2, long arg3, long arg4);
long sys_fakeroot_id(long nr, ucontext_t* uc);

}  // namespace plx
