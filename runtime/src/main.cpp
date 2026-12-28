#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__GLIBC__) && defined(__NR_rseq)
#include <sys/rseq.h>
#if defined(__x86_64__)
#include <asm/prctl.h>
#endif
#endif

#include "arch.hpp"
#include "elf_loader.hpp"
#include "rt_util.hpp"
#include "seccomp.hpp"
#include "state.hpp"
#include "sysvshm.hpp"

namespace plx {
PlxState g_state{};
}  // namespace plx

namespace {

void usage() {
    fprintf(stderr,
            "Usage: pocketlinux [options] -- <program> [args...]\n"
            "  --root <dir>       Path to guest Linux rootfs\n"
            "  --phone <dir>      Host directory mounted as /mnt/phone\n"
            "  --fakeroot <0|1>   Enable fakeroot metadata (default: 1)\n"
            "  --inherit-env      Use the environment prepared by the session host instead of Debian defaults\n"
            "  --log <file>       Log file path\n"
            "  -v                 Verbose logging\n"
            "  --probe            Print runtime capabilities and exit\n");
}

void strip_trailing_slash(char* path) {
    size_t l = strlen(path);
    while (l > 1 && path[l - 1] == '/') path[--l] = '\0';
}

void unregister_host_rseq() {
#if defined(__GLIBC__) && defined(__NR_rseq)
    if (__rseq_size == 0) return;
    unsigned long tp = 0;
#if defined(__x86_64__)
    if (plx::raw_syscall2(__NR_arch_prctl, ARCH_GET_FS, reinterpret_cast<long>(&tp)) != 0 || tp == 0) return;
#elif defined(__aarch64__)
    asm volatile("mrs %0, tpidr_el0" : "=r"(tp));
    if (tp == 0) return;
#else
    return;
#endif
    auto rseq_addr = static_cast<long>(static_cast<uintptr_t>(tp) + __rseq_offset);
    // Kernel requires the exact registered length (>= 32 bytes / ORIG_RSEQ_SIZE),
    // whereas glibc sets __rseq_size to active feature size (20) on older ABI.
    uint32_t rseq_len = __rseq_size < 32u ? 32u : __rseq_size;
    long rc = plx::raw_syscall4(__NR_rseq, rseq_addr, rseq_len, RSEQ_FLAG_UNREGISTER, RSEQ_SIG);
    if (rc != 0 && rseq_len != 32u) {
        plx::raw_syscall4(__NR_rseq, rseq_addr, 32u, RSEQ_FLAG_UNREGISTER, RSEQ_SIG);
    }
#endif
}

}  // namespace

int main(int argc, char** argv, char** envp) {
    // Snapshot once before any guest threads start. Never toggle the mask during open().
    mode_t inherited = umask(0777);
    umask(inherited);
    plx::g_state.creation_mask.store(inherited, std::memory_order_relaxed);
    plx::g_state.fakeroot = true;
    plx::g_state.log_fd = -1;
    plx::g_state.page_size = getauxval(AT_PAGESZ);
    if (!plx::g_state.page_size) plx::g_state.page_size = 4096;
    plx::g_state.hwcap = getauxval(AT_HWCAP);
    plx::g_state.hwcap2 = getauxval(AT_HWCAP2);
    plx::g_state.vdso_addr = getauxval(AT_SYSINFO_EHDR);
    plx::g_state.clktck = getauxval(AT_CLKTCK);
    if (!plx::g_state.clktck) plx::g_state.clktck = 100;
    plx::g_state.self_pid = getpid();
    plx::rt_str_copy(plx::g_state.cwd_vpath, sizeof(plx::g_state.cwd_vpath), "/");

    const char* root_arg = nullptr;
    const char* phone_arg = nullptr;
    const char* log_arg = nullptr;
    bool probe = false, inherit_env = false;
    int prog_idx = -1;
    int shm_table_fd = -1;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--") == 0) {
            prog_idx = i + 1;
            break;
        } else if (strcmp(argv[i], "--root") == 0 && i + 1 < argc) {
            root_arg = argv[++i];
        } else if (strcmp(argv[i], "--phone") == 0 && i + 1 < argc) {
            phone_arg = argv[++i];
        } else if (strcmp(argv[i], "--fakeroot") == 0 && i + 1 < argc) {
            plx::g_state.fakeroot = (atoi(argv[++i]) != 0);
        } else if (strcmp(argv[i], "--log") == 0 && i + 1 < argc) {
            log_arg = argv[++i];
        } else if (strcmp(argv[i], "--shm-table-fd") == 0 && i + 1 < argc) {
            char* end = nullptr;
            long fd = strtol(argv[++i], &end, 10);
            if (*end || fd < 3 || fd > INT_MAX) return 2;
            shm_table_fd = static_cast<int>(fd);
        } else if (strcmp(argv[i], "--inherit-env") == 0) {
            inherit_env = true;
        } else if (strcmp(argv[i], "-v") == 0) {
            plx::g_state.verbose = true;
        } else if (strcmp(argv[i], "--probe") == 0) {
            probe = true;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage();
            return 0;
        } else {
            prog_idx = i;
            break;
        }
    }

    if (probe) {
        plx::capture_host_ranges();
        printf("arch=%s page_size=%lu host_ranges=%zu runtime_ranges=%zu seccomp=ready\n",
               plx::kArchName,
               static_cast<unsigned long>(plx::g_state.page_size),
               plx::g_state.host_range_count,
               plx::g_state.runtime_range_count);
        return 0;
    }

    if (!root_arg || prog_idx < 0 || prog_idx >= argc) {
        usage();
        return 2;
    }

    if (log_arg) {
        plx::g_state.log_fd = open(log_arg, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        fprintf(stderr, "[plx] runtime started, page size %lu\n",
                static_cast<unsigned long>(plx::g_state.page_size));
    }

    char resolved_root[PATH_MAX];
    if (!realpath(root_arg, resolved_root)) {
        fprintf(stderr, "[plx] invalid --root '%s': %s\n", root_arg, strerror(errno));
        return 1;
    }
    strip_trailing_slash(resolved_root);
    plx::rt_str_copy(plx::g_state.rootfs, sizeof(plx::g_state.rootfs), resolved_root);
    plx::g_state.rootfs_len = strlen(plx::g_state.rootfs);

    if (phone_arg) {
        char resolved_phone[PATH_MAX];
        if (realpath(phone_arg, resolved_phone)) {
            strip_trailing_slash(resolved_phone);
            plx::rt_str_copy(plx::g_state.phone_dir, sizeof(plx::g_state.phone_dir), resolved_phone);
            plx::g_state.phone_dir_len = strlen(plx::g_state.phone_dir);
        }
    }

    // Ensure basic guest dirs and chdir into rootfs.
    if (!plx::sysvshm_init(shm_table_fd)) {
        fprintf(stderr, "[plx] failed to map the SysV shared memory table\n");
        return 1;
    }
    if (shm_table_fd >= 0) close(shm_table_fd);
    if (chdir(plx::g_state.rootfs) != 0) {
        fprintf(stderr, "[plx] chdir(%s) failed: %s\n", plx::g_state.rootfs, strerror(errno));
        return 1;
    }

    // Allocate dedicated 256 KB altstack for SIGSYS (prevents self-munmap during execve).
    void* alt = mmap(nullptr, plx::kAltStackSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (alt == MAP_FAILED) {
        fprintf(stderr, "[plx] altstack mmap failed: %s\n", strerror(errno));
        return 1;
    }
    stack_t ss{};
    ss.ss_sp = alt;
    ss.ss_size = plx::kAltStackSize;
    ss.ss_flags = 0;
    if (sigaltstack(&ss, nullptr) != 0) {
        fprintf(stderr, "[plx] sigaltstack failed: %s\n", strerror(errno));
        return 1;
    }
    plx::g_state.altstack_base = reinterpret_cast<uint64_t>(alt);
    plx::g_state.altstack_size = plx::kAltStackSize;

    // Capture our runtime/text ranges BEFORE loading the guest ELF.
    plx::capture_host_ranges();
    if (log_arg) fprintf(stderr, "[plx] root ready, executable ranges %zu, runtime ranges %zu\n",
                         plx::g_state.host_range_count, plx::g_state.runtime_range_count);
    if (!plx::g_state.host_range_count || !plx::g_state.runtime_range_count) {
        fprintf(stderr, "[plx] cannot identify runtime mappings\n");
        return 126;
    }

    // Load initial guest ELF/script while still in host context (uc == nullptr).
    const char* guest_prog = argv[prog_idx];
    const char* const* guest_argv = &argv[prog_idx];
    const char* default_env[] = {
        "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
        "HOME=/root",
        "USER=root",
        "LOGNAME=root",
        "TERM=xterm-256color",
        "LANG=C.UTF-8",
        nullptr,
    };
    // A standalone CLI launch should not pass host paths or credentials to Debian.
    const char* const* use_env = (inherit_env && envp && envp[0]) ? envp : default_env;

    plx::GuestEntry entry{};
    int rc = plx::load_and_exec(AT_FDCWD, guest_prog, guest_argv, use_env, 0, nullptr, &entry);
    if (rc < 0) {
        fprintf(stderr, "[plx] failed to load '%s': %s\n", guest_prog, strerror(-rc));
        return 126;
    }

    // Install SIGSYS handler & selective seccomp-BPF filter, then jump into ld-linux!
    plx::install_seccomp_and_signals();
    plx::rt_log_line(plx::g_state.log_fd, "[plx] entering Debian loader");
    unregister_host_rseq();
    plx::plx_jump_to_guest(entry.sp, entry.pc);
}
