#pragma once

#include <atomic>
#include <sys/mman.h>

#include "arch.hpp"
#include "state.hpp"

namespace plx {

// A guest can replace our SIGSYS altstack with a 16 KiB stack (Firefox).
// Keep PATH_MAX arrays off it. Guest TLS and libc allocators are unsafe in
// signal context. Each concurrent or nested operation gets its own slot.
// Never wait for another handler. When all slots are busy use a private map.
class PathScratch {
    using Path = char[kMaxPath];
    struct Slot {
        std::atomic_flag busy;
        Path paths[4];
    };
    static inline Slot pool[8]{};
    Slot* slot = nullptr;
    Path* paths = nullptr;

public:
    PathScratch(const PathScratch&) = delete;
    PathScratch& operator=(const PathScratch&) = delete;

    PathScratch() {
        for (auto& entry : pool) {
            if (!entry.busy.test_and_set(std::memory_order_acquire)) {
                slot = &entry;
                paths = entry.paths;
                return;
            }
        }
        long p = raw_syscall6(__NR_mmap, 0, sizeof(Slot::paths), PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p > 0) paths = reinterpret_cast<Path*>(p);
    }

    ~PathScratch() {
        if (slot) slot->busy.clear(std::memory_order_release);
        else if (paths) raw_syscall2(__NR_munmap, reinterpret_cast<long>(paths), sizeof(Slot::paths));
    }

    explicit operator bool() const { return paths != nullptr; }
    Path& operator[](size_t i) { return paths[i]; }
};

}  // namespace plx
