// Linux Vulkan ICD (libvulkan_pocket.so) for PocketLinux.
// Exports the standard Vulkan loader ICD entry points and forwards Vulkan calls over a direct
// AF_UNIX SOCK_SEQPACKET + SCM_RIGHTS memfd transport to the Android pntvk daemon
// (/run/pocket/vk.sock, woken on demand via /run/pocket/control.sock).
//
// Clean-room self-contained ABI definitions: no external Vulkan SDK headers required.
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "icd_client.hpp"
#include "vk_protocol.hpp"

#ifndef VKAPI_CALL
#define VKAPI_CALL
#endif

#ifndef PLX_EXPORT
#define PLX_EXPORT __attribute__((visibility("default")))
#endif

namespace {

// Minimal standard Vulkan C ABI constants & types (self-contained, no Vulkan SDK headers).
using VkResult = int32_t;
using VkFlags = uint32_t;
using VkBool32 = uint32_t;
using VkDeviceSize = uint64_t;
using VkInstance = void*;
using VkPhysicalDevice = void*;
using VkDevice = void*;
using VkQueue = void*;
using PFN_vkVoidFunction = void (*)();

constexpr VkResult VK_SUCCESS = 0;
constexpr VkResult VK_TIMEOUT = 2;
constexpr VkResult VK_INCOMPLETE = 5;
constexpr VkResult VK_ERROR_OUT_OF_HOST_MEMORY = -1;
constexpr VkResult VK_ERROR_INITIALIZATION_FAILED = -3;
constexpr VkResult VK_ERROR_DEVICE_LOST = -4;
constexpr VkResult VK_ERROR_EXTENSION_NOT_PRESENT = -7;

constexpr uint32_t kIcdMagic = 0x01CDC0DEu;
constexpr uint32_t kSupportedIcdVersion = 5;

struct DispatchableObject {
    uintptr_t loader_magic = kIcdMagic;
    uint64_t remote_handle = 0;
};

struct VkExtensionProperties {
    char extensionName[256];
    uint32_t specVersion;
};

struct VkExtent3D {
    uint32_t width, height, depth;
};

struct VkQueueFamilyProperties {
    VkFlags queueFlags;
    uint32_t queueCount;
    uint32_t timestampValidBits;
    VkExtent3D minImageTransferGranularity;
};

struct VkQueueFamilyProperties2 {
    uint32_t sType;
    void* pNext;
    VkQueueFamilyProperties queueFamilyProperties;
};

struct VkMemoryType {
    VkFlags propertyFlags;
    uint32_t heapIndex;
};

struct VkMemoryHeap {
    VkDeviceSize size;
    VkFlags flags;
};

struct VkPhysicalDeviceMemoryProperties {
    uint32_t memoryTypeCount;
    VkMemoryType memoryTypes[32];
    uint32_t memoryHeapCount;
    VkMemoryHeap memoryHeaps[16];
};
static_assert(sizeof(VkPhysicalDeviceMemoryProperties) == 520);

struct VkPhysicalDeviceMemoryProperties2 {
    uint32_t sType;
    void* pNext;
    VkPhysicalDeviceMemoryProperties memoryProperties;
};

struct VkPhysicalDeviceFeatures {
    VkBool32 fields[55];
};
static_assert(sizeof(VkPhysicalDeviceFeatures) == 220);

struct VkPhysicalDeviceFeatures2 {
    uint32_t sType;
    void* pNext;
    VkPhysicalDeviceFeatures features;
};

// Exact Khronos Vulkan 1.0 VkPhysicalDeviceLimits ABI layout (504 bytes).
struct VkPhysicalDeviceLimits {
    uint32_t maxImageDimension1D;                 // +0
    uint32_t maxImageDimension2D;                 // +4
    uint32_t maxImageDimension3D;                 // +8
    uint32_t maxImageDimensionCube;               // +12
    uint32_t maxImageArrayLayers;                 // +16
    uint32_t maxTexelBufferElements;              // +20
    uint32_t maxUniformBufferRange;               // +24
    uint32_t maxStorageBufferRange;               // +28
    uint32_t maxPushConstantsSize;                // +32
    uint32_t maxMemoryAllocationCount;            // +36
    uint32_t maxSamplerAllocationCount;           // +40
    uint32_t pad_pre_granularity;                 // +44 (align 8)
    VkDeviceSize bufferImageGranularity;          // +48
    VkDeviceSize sparseAddressSpaceSize;          // +56
    uint32_t maxBoundDescriptorSets;              // +64
    uint32_t pad_mid[63];                         // +68 .. +319
    VkDeviceSize minUniformBufferOffsetAlignment; // +320
    VkDeviceSize minStorageBufferOffsetAlignment; // +328
    uint32_t pad_tail[42];                        // +336 .. +503
};
static_assert(sizeof(VkPhysicalDeviceLimits) == 504);
static_assert(offsetof(VkPhysicalDeviceLimits, maxImageDimension2D) == 4);
static_assert(offsetof(VkPhysicalDeviceLimits, maxPushConstantsSize) == 32);
static_assert(offsetof(VkPhysicalDeviceLimits, maxBoundDescriptorSets) == 64);
static_assert(offsetof(VkPhysicalDeviceLimits, minUniformBufferOffsetAlignment) == 320);
static_assert(offsetof(VkPhysicalDeviceLimits, minStorageBufferOffsetAlignment) == 328);

struct VkPhysicalDeviceProperties {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t deviceType;
    char deviceName[256];
    uint8_t pipelineCacheUUID[16];
    VkPhysicalDeviceLimits limits;
    uint8_t sparseProperties[20];
};
static_assert(sizeof(VkPhysicalDeviceProperties) == 824);
static_assert(offsetof(VkPhysicalDeviceProperties, deviceName) == 20);
static_assert(offsetof(VkPhysicalDeviceProperties, limits) == 296);

struct VkPhysicalDeviceProperties2 {
    uint32_t sType;
    void* pNext;
    VkPhysicalDeviceProperties properties;
};

struct MappedBlock {
    uint32_t id = 0;
    void* ptr = nullptr;
    size_t size = 0;
};

struct CachedQueue {
    uint64_t device_handle = 0;
    uint32_t family = 0;
    uint32_t index = 0;
    DispatchableObject* obj = nullptr;
};

uint64_t monotonic_ns() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ull + static_cast<uint64_t>(ts.tv_nsec);
}

void wake_host_vulkan() {
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const char* path = "/run/pocket/control.sock";
    std::memcpy(addr.sun_path, path, std::strlen(path) + 1);
    const socklen_t len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + std::strlen(path) + 1);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), len) == 0) {
        static const char kMsg[] = "vulkan\n";
        ssize_t ignored = ::send(fd, kMsg, sizeof(kMsg) - 1, MSG_NOSIGNAL);
        (void)ignored;
    }
    ::close(fd);
}

class PosixTransport {
public:
    pntvk::i32 escape(pntvk::Escape& e) {
        if (e.magic != pntvk::Escape::kMagic) return -1;
        switch (e.op) {
        case pntvk::Escape::Connect:
            return op_connect(e);
        case pntvk::Escape::Disconnect:
            op_disconnect();
            return 0;
        case pntvk::Escape::Query:
            return op_query(e);
        case pntvk::Escape::MapMemoryFd:
            return op_map_memory(e);
        case pntvk::Escape::Wake:
            return op_wake();
        case pntvk::Escape::Wait:
            return op_wait(e);
        case pntvk::Escape::QueryInfo:
            if (!header_) return -1;
            e.a = header_->version;
            e.b = header_->api_version;
            e.p = header_->max_physical_devices;
            return 0;
        default:
            return -1;
        }
    }

private:
    int sock_fd_ = -1;
    int ring_fd_ = -1;
    void* map_ = nullptr;
    size_t map_size_ = 0;
    pntvk::Header* header_ = nullptr;
    pthread_mutex_t io_lock_ = PTHREAD_MUTEX_INITIALIZER;
    std::vector<MappedBlock> maps_;

    static const char* socket_path() {
        const char* env = std::getenv("POCKETLINUX_VK_SOCK");
        return (env && env[0] != '\0') ? env : "/run/pocket/vk.sock";
    }

    int connect_seqpacket(const char* path) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const size_t plen = std::strlen(path);
        if (plen >= sizeof(addr.sun_path)) return -1;
        std::memcpy(addr.sun_path, path, plen + 1);
        const socklen_t alen = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + plen + 1);

        int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd < 0) return -1;
        int buf_sz = 256 * 1024;
        (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf_sz, sizeof(buf_sz));
        (void)::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf_sz, sizeof(buf_sz));
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), alen) != 0) {
            const int err = errno;
            ::close(fd);
            errno = err;
            return -1;
        }
        return fd;
    }

    bool recv_fd_handshake(int sock, uint32_t& out_word, int& out_fd) {
        out_word = 0;
        out_fd = -1;
        iovec iov{&out_word, sizeof(out_word)};
        alignas(struct cmsghdr) char ctrl[CMSG_SPACE(sizeof(int))] = {};
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = ctrl;
        msg.msg_controllen = sizeof(ctrl);
        ssize_t n = -1;
        do {
            n = ::recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
        } while (n < 0 && errno == EINTR);
        if (n != static_cast<ssize_t>(sizeof(out_word))) return false;
        for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm != nullptr; cm = CMSG_NXTHDR(&msg, cm)) {
            if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS &&
                cm->cmsg_len >= CMSG_LEN(sizeof(int))) {
                std::memcpy(&out_fd, CMSG_DATA(cm), sizeof(out_fd));
                break;
            }
        }
        return out_fd >= 0;
    }

    pntvk::i32 op_connect(pntvk::Escape& e) {
        op_disconnect();
        const char* path = socket_path();
        int fd = -1;
        bool woke = false;
        for (int attempt = 0; attempt < 30; ++attempt) {
            fd = connect_seqpacket(path);
            if (fd >= 0) break;
            if (errno == ENOENT || errno == ECONNREFUSED) {
                if (!woke) {
                    wake_host_vulkan();
                    woke = true;
                }
                usleep(50000);
                continue;
            }
            break;
        }
        if (fd < 0) return -1;

        uint32_t magic = 0;
        int rfd = -1;
        if (!recv_fd_handshake(fd, magic, rfd) || magic != pntvk::kEscapeMagic) {
            if (rfd >= 0) ::close(rfd);
            ::close(fd);
            return -1;
        }

        const size_t sz = static_cast<size_t>(pntvk::kHeaderBytes) + pntvk::kRingSize;
        void* m = ::mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, rfd, 0);
        if (m == MAP_FAILED) {
            ::close(rfd);
            ::close(fd);
            return -1;
        }

        auto* hdr = reinterpret_cast<pntvk::Header*>(m);
        const uint64_t deadline = monotonic_ns() + 2'000'000'000ull;
        while (__atomic_load_n(&hdr->ready, __ATOMIC_ACQUIRE) == 0) {
            if (__atomic_load_n(&hdr->lost, __ATOMIC_ACQUIRE) != 0 || monotonic_ns() >= deadline) {
                ::munmap(m, sz);
                ::close(rfd);
                ::close(fd);
                return -1;
            }
            struct timespec ts{0, 20'000'000};
            syscall(SYS_futex, const_cast<uint32_t*>(reinterpret_cast<volatile uint32_t*>(&hdr->ready)),
                    FUTEX_WAIT, 0, &ts, nullptr, 0);
        }

        sock_fd_ = fd;
        ring_fd_ = rfd;
        map_ = m;
        map_size_ = sz;
        header_ = hdr;
        e.p = static_cast<pntvk::u64>(reinterpret_cast<uintptr_t>(hdr));
        return 0;
    }

    void op_disconnect() {
        pthread_mutex_lock(&io_lock_);
        for (const auto& b : maps_) {
            if (b.ptr && b.size) ::munmap(b.ptr, b.size);
        }
        maps_.clear();
        if (map_ && map_ != MAP_FAILED) {
            ::munmap(map_, map_size_);
        }
        map_ = nullptr;
        map_size_ = 0;
        header_ = nullptr;
        if (ring_fd_ >= 0) {
            ::close(ring_fd_);
            ring_fd_ = -1;
        }
        if (sock_fd_ >= 0) {
            ::close(sock_fd_);
            sock_fd_ = -1;
        }
        pthread_mutex_unlock(&io_lock_);
    }

    pntvk::i32 op_query(pntvk::Escape& e) {
        if (!e.p) return -1;
        auto* qb = reinterpret_cast<pntvk::QueryBuffer*>(static_cast<uintptr_t>(e.p));
        if (qb->in_size > pntvk::kMaxQueryBytes || qb->out_size > pntvk::kMaxQueryBytes) return -1;

        pthread_mutex_lock(&io_lock_);
        if (sock_fd_ < 0 || !header_) {
            pthread_mutex_unlock(&io_lock_);
            return -1;
        }

        pntvk::ControlHeader ch{};
        ch.kind = pntvk::ControlKind::Query;
        ch.op = qb->op;
        ch.size = qb->in_size;
        ch.flags = 0;
        ch.arg = 0;

        iovec iov[2]{};
        size_t iov_cnt = 1;
        iov[0] = {&ch, sizeof(ch)};
        if (qb->in_size > 0 && qb->in_ptr != 0) {
            iov[1] = {reinterpret_cast<void*>(static_cast<uintptr_t>(qb->in_ptr)), qb->in_size};
            iov_cnt = 2;
        } else if (qb->in_size > 0) {
            pthread_mutex_unlock(&io_lock_);
            return -1;
        }

        msghdr msg{};
        msg.msg_iov = iov;
        msg.msg_iovlen = iov_cnt;
        ssize_t sent = -1;
        do {
            sent = ::sendmsg(sock_fd_, &msg, MSG_NOSIGNAL);
        } while (sent < 0 && errno == EINTR);
        if (sent != static_cast<ssize_t>(sizeof(ch) + qb->in_size)) {
            pthread_mutex_unlock(&io_lock_);
            return -1;
        }

        std::vector<uint8_t> rbuf(sizeof(pntvk::ControlReply) + pntvk::kMaxQueryBytes);
        ssize_t n = -1;
        do {
            n = ::recv(sock_fd_, rbuf.data(), rbuf.size(), 0);
        } while (n < 0 && errno == EINTR);
        pthread_mutex_unlock(&io_lock_);

        if (n < static_cast<ssize_t>(sizeof(pntvk::ControlReply))) return -1;
        pntvk::ControlReply reply{};
        std::memcpy(&reply, rbuf.data(), sizeof(reply));
        const size_t avail = static_cast<size_t>(n) - sizeof(reply);
        if (reply.size > avail || reply.size > pntvk::kMaxQueryBytes) return -1;
        if (reply.status != 0) return reply.status;

        const uint32_t copy = std::min<uint32_t>(reply.size, qb->out_size);
        if (copy > 0 && qb->out_ptr != 0) {
            std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(qb->out_ptr)),
                        rbuf.data() + sizeof(reply), copy);
        }
        qb->bytes_written = copy;
        return 0;
    }

    pntvk::i32 op_map_memory(pntvk::Escape& e) {
        const uint64_t size = e.p;
        if (!size || size > pntvk::kMaxMemoryMapBytes) return -1;

        pthread_mutex_lock(&io_lock_);
        if (sock_fd_ < 0 || !header_) {
            pthread_mutex_unlock(&io_lock_);
            return -1;
        }
        pntvk::ControlHeader ch{};
        ch.kind = pntvk::ControlKind::MapMemoryFd;
        ch.op = 0;
        ch.size = 0;
        ch.flags = e.b;
        ch.arg = size;
        ssize_t sent = -1;
        do {
            sent = ::send(sock_fd_, &ch, sizeof(ch), MSG_NOSIGNAL);
        } while (sent < 0 && errno == EINTR);
        if (sent != static_cast<ssize_t>(sizeof(ch))) {
            pthread_mutex_unlock(&io_lock_);
            return -1;
        }

        uint32_t id = 0;
        int mem_fd = -1;
        const bool ok = recv_fd_handshake(sock_fd_, id, mem_fd);
        pthread_mutex_unlock(&io_lock_);

        if (!ok || id == 0 || mem_fd < 0) {
            if (mem_fd >= 0) ::close(mem_fd);
            return -1;
        }
        void* ptr = ::mmap(nullptr, static_cast<size_t>(size), PROT_READ | PROT_WRITE, MAP_SHARED, mem_fd, 0);
        ::close(mem_fd);
        if (ptr == MAP_FAILED) return -1;

        pthread_mutex_lock(&io_lock_);
        maps_.push_back({id, ptr, static_cast<size_t>(size)});
        pthread_mutex_unlock(&io_lock_);

        e.b = id;
        e.p = static_cast<pntvk::u64>(reinterpret_cast<uintptr_t>(ptr));
        return 0;
    }

    pntvk::i32 op_wake() {
        if (!header_) return -1;
        syscall(SYS_futex, const_cast<uint32_t*>(reinterpret_cast<volatile uint32_t*>(&header_->sleeping)),
                FUTEX_WAKE, 1, nullptr, nullptr, 0);
        return 0;
    }

    pntvk::i32 op_wait(const pntvk::Escape& e) {
        if (!header_) return -1;
        const uint32_t target = e.a;
        const uint64_t deadline = monotonic_ns() + static_cast<uint64_t>(e.b) * 1'000'000ull;
        __atomic_fetch_add(&header_->waiting, 1u, __ATOMIC_ACQ_REL);
        int rc = -1;
        for (;;) {
            const uint32_t seen = __atomic_load_n(&header_->completed, __ATOMIC_ACQUIRE);
            if (static_cast<int32_t>(seen - target) >= 0) {
                rc = 0;
                break;
            }
            if (__atomic_load_n(&header_->lost, __ATOMIC_ACQUIRE) != 0) {
                rc = -1;
                break;
            }
            const uint64_t now = monotonic_ns();
            if (now >= deadline) {
                rc = -1;
                break;
            }
            const uint64_t rem = deadline - now;
            struct timespec ts{};
            ts.tv_sec = static_cast<time_t>(rem / 1'000'000'000ull);
            ts.tv_nsec = static_cast<long>(rem % 1'000'000'000ull);
            syscall(SYS_futex, const_cast<uint32_t*>(reinterpret_cast<volatile uint32_t*>(&header_->completed)),
                    FUTEX_WAIT, seen, &ts, nullptr, 0);
        }
        __atomic_fetch_sub(&header_->waiting, 1u, __ATOMIC_ACQ_REL);
        return rc;
    }
};

pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
PosixTransport g_transport;
pntvk::IcdClient* g_client = nullptr;
std::vector<DispatchableObject*> g_physicals;
std::vector<CachedQueue> g_queues;

pntvk::IcdClient* get_client() {
    pthread_mutex_lock(&g_lock);
    if (!g_client || !g_client->connected()) {
        if (g_client) {
            g_client->disconnect();
            delete g_client;
            g_client = nullptr;
        }
        auto* c = new pntvk::IcdClient([](pntvk::Escape& e) { return g_transport.escape(e); });
        if (c->connect()) g_client = c;
        else delete c;
    }
    pntvk::IcdClient* out = g_client;
    pthread_mutex_unlock(&g_lock);
    return out;
}

uint64_t handle_of(VkPhysicalDevice pd) {
    return pd ? reinterpret_cast<DispatchableObject*>(pd)->remote_handle : 0;
}

VkResult VKAPI_CALL pnt_vkEnumerateInstanceVersion(uint32_t* pApiVersion) {
    if (!pApiVersion) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) {
        *pApiVersion = (1u << 22);
        return VK_SUCCESS;
    }
    pntvk::u32 ver = 0;
    if (!c->get_instance_version(ver)) return VK_ERROR_DEVICE_LOST;
    *pApiVersion = ver;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkEnumerateInstanceExtensionProperties(const char* pLayerName, uint32_t* pCount,
                                                               VkExtensionProperties* pProps) {
    if (pLayerName) return VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) {
        *pCount = 0;
        return VK_SUCCESS;
    }
    std::vector<pntvk::ExtensionPropertyPayload> exts;
    if (!c->enumerate_instance_extensions(exts)) return VK_ERROR_DEVICE_LOST;
    if (!pProps) {
        *pCount = static_cast<uint32_t>(exts.size());
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, static_cast<uint32_t>(exts.size()));
    for (uint32_t i = 0; i < copy; ++i) {
        std::memset(&pProps[i], 0, sizeof(VkExtensionProperties));
        std::strncpy(pProps[i].extensionName, exts[i].name, sizeof(pProps[i].extensionName) - 1);
        pProps[i].specVersion = exts[i].spec_version;
    }
    *pCount = copy;
    return copy < exts.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char* pLayerName,
                                                             uint32_t* pCount, VkExtensionProperties*) {
    if (pLayerName) return VK_ERROR_EXTENSION_NOT_PRESENT;
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    *pCount = 0;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkCreateInstance(const void*, const void*, VkInstance* pInstance) {
    if (!pInstance) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_INITIALIZATION_FAILED;
    auto* inst = new DispatchableObject{};
    inst->remote_handle = 1;
    *pInstance = inst;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyInstance(VkInstance instance, const void*) {
    delete reinterpret_cast<DispatchableObject*>(instance);
}

VkResult VKAPI_CALL pnt_vkEnumeratePhysicalDevices(VkInstance, uint32_t* pCount, VkPhysicalDevice* pDevices) {
    if (!pCount) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    std::vector<pntvk::u64> handles;
    if (!c->enumerate_physical_devices(handles)) return VK_ERROR_DEVICE_LOST;

    pthread_mutex_lock(&g_lock);
    if (g_physicals.size() < handles.size()) g_physicals.resize(handles.size(), nullptr);
    for (size_t i = 0; i < handles.size(); ++i) {
        if (!g_physicals[i]) g_physicals[i] = new DispatchableObject{};
        g_physicals[i]->remote_handle = handles[i];
    }
    const uint32_t total = static_cast<uint32_t>(handles.size());
    if (!pDevices) {
        *pCount = total;
        pthread_mutex_unlock(&g_lock);
        return VK_SUCCESS;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, total);
    for (uint32_t i = 0; i < copy; ++i) pDevices[i] = g_physicals[i];
    *pCount = copy;
    pthread_mutex_unlock(&g_lock);
    return copy < total ? VK_INCOMPLETE : VK_SUCCESS;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties* pProps) {
    if (!pProps) return;
    std::memset(pProps, 0, sizeof(*pProps));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    pntvk::PhysicalDevicePropsPayload p{};
    if (!c->get_physical_device_properties(handle_of(pd), p)) return;
    pProps->apiVersion = p.api_version;
    pProps->driverVersion = p.driver_version;
    pProps->vendorID = p.vendor_id;
    pProps->deviceID = p.device_id;
    pProps->deviceType = p.device_type;
    std::memcpy(pProps->deviceName, p.device_name, sizeof(pProps->deviceName) - 1);
    pProps->deviceName[sizeof(pProps->deviceName) - 1] = '\0';
    std::memcpy(pProps->pipelineCacheUUID, p.pipeline_cache_uuid, sizeof(pProps->pipelineCacheUUID));
    pProps->limits.maxImageDimension2D = p.max_image_dimension_2d;
    pProps->limits.maxBoundDescriptorSets = p.max_bound_descriptor_sets;
    pProps->limits.maxPushConstantsSize = p.max_push_constants_size;
    pProps->limits.minUniformBufferOffsetAlignment = p.min_uniform_buffer_offset_alignment;
    pProps->limits.minStorageBufferOffsetAlignment = p.min_storage_buffer_offset_alignment;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2* pProps) {
    if (!pProps) return;
    pnt_vkGetPhysicalDeviceProperties(pd, &pProps->properties);
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceFeatures(VkPhysicalDevice pd, VkPhysicalDeviceFeatures* pFeatures) {
    if (!pFeatures) return;
    std::memset(pFeatures, 0, sizeof(*pFeatures));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    pntvk::PhysicalDeviceFeaturesPayload p{};
    if (!c->get_physical_device_features(handle_of(pd), p)) return;
    for (uint32_t i = 0; i < 55; ++i) pFeatures->fields[i] = (p.bitmask_lo & (1ull << i)) ? 1u : 0u;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2* pFeatures) {
    if (!pFeatures) return;
    pnt_vkGetPhysicalDeviceFeatures(pd, &pFeatures->features);
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties* pMem) {
    if (!pMem) return;
    std::memset(pMem, 0, sizeof(*pMem));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    pntvk::MemoryPropertiesPayload p{};
    if (!c->get_physical_device_memory_properties(handle_of(pd), p)) return;
    pMem->memoryTypeCount = std::min<uint32_t>(p.memory_type_count, 32u);
    pMem->memoryHeapCount = std::min<uint32_t>(p.memory_heap_count, 16u);
    for (uint32_t i = 0; i < pMem->memoryTypeCount; ++i) {
        pMem->memoryTypes[i].propertyFlags = p.memory_types[i].property_flags;
        pMem->memoryTypes[i].heapIndex = p.memory_types[i].heap_index;
    }
    for (uint32_t i = 0; i < pMem->memoryHeapCount; ++i) {
        pMem->memoryHeaps[i].size = p.memory_heaps[i].size;
        pMem->memoryHeaps[i].flags = p.memory_heaps[i].flags;
    }
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties2* pMem) {
    if (!pMem) return;
    pnt_vkGetPhysicalDeviceMemoryProperties(pd, &pMem->memoryProperties);
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice pd, uint32_t* pCount,
                                                             VkQueueFamilyProperties* pProps) {
    if (!pCount) return;
    pntvk::IcdClient* c = get_client();
    if (!c) {
        *pCount = 0;
        return;
    }
    std::vector<pntvk::QueueFamilyPropsPayload> qf;
    if (!c->get_physical_device_queue_families(handle_of(pd), qf)) {
        *pCount = 0;
        return;
    }
    if (!pProps) {
        *pCount = static_cast<uint32_t>(qf.size());
        return;
    }
    const uint32_t copy = std::min<uint32_t>(*pCount, static_cast<uint32_t>(qf.size()));
    for (uint32_t i = 0; i < copy; ++i) {
        pProps[i].queueFlags = qf[i].queue_flags;
        pProps[i].queueCount = qf[i].queue_count;
        pProps[i].timestampValidBits = qf[i].timestamp_valid_bits;
        pProps[i].minImageTransferGranularity = {
            qf[i].min_image_transfer_granularity[0],
            qf[i].min_image_transfer_granularity[1],
            qf[i].min_image_transfer_granularity[2],
        };
    }
    *pCount = copy;
}

void VKAPI_CALL pnt_vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice pd, uint32_t* pCount,
                                                              VkQueueFamilyProperties2* pProps) {
    if (!pCount) return;
    if (!pProps) {
        pnt_vkGetPhysicalDeviceQueueFamilyProperties(pd, pCount, nullptr);
        return;
    }
    std::vector<VkQueueFamilyProperties> tmp(*pCount);
    pnt_vkGetPhysicalDeviceQueueFamilyProperties(pd, pCount, tmp.data());
    for (uint32_t i = 0; i < *pCount; ++i) {
        pProps[i].queueFamilyProperties = tmp[i];
    }
}

VkResult VKAPI_CALL pnt_vkCreateDevice(VkPhysicalDevice pd, const void*, const void*, VkDevice* pDevice) {
    if (!pDevice) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    pntvk::u64 pd_handle = handle_of(pd);
    pntvk::u64 dev_handle = 0;
    pntvk::u32 written = 0;
    if (!c->query(pntvk::Op::CreateDevice, &pd_handle, sizeof(pd_handle), &dev_handle, sizeof(dev_handle), &written) ||
        written != sizeof(dev_handle) || !dev_handle) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto* dev = new DispatchableObject{};
    dev->remote_handle = dev_handle;
    *pDevice = dev;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyDevice(VkDevice device, const void*) {
    if (!device) return;
    auto* obj = reinterpret_cast<DispatchableObject*>(device);
    const uint64_t dh = obj->remote_handle;
    if (pntvk::IcdClient* c = get_client()) {
        (void)c->query(pntvk::Op::DestroyDevice, &dh, sizeof(dh), nullptr, 0, nullptr);
    }
    pthread_mutex_lock(&g_lock);
    for (size_t i = 0; i < g_queues.size();) {
        if (g_queues[i].device_handle == dh) {
            delete g_queues[i].obj;
            g_queues.erase(g_queues.begin() + static_cast<ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    pthread_mutex_unlock(&g_lock);
    delete obj;
}

void VKAPI_CALL pnt_vkGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex, VkQueue* pQueue) {
    if (!pQueue) return;
    *pQueue = nullptr;
    if (!device) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pthread_mutex_lock(&g_lock);
    for (const auto& q : g_queues) {
        if (q.device_handle == dev->remote_handle && q.family == queueFamilyIndex && q.index == queueIndex) {
            *pQueue = q.obj;
            pthread_mutex_unlock(&g_lock);
            return;
        }
    }
    auto* obj = new DispatchableObject{};
    obj->remote_handle = dev->remote_handle;
    g_queues.push_back({dev->remote_handle, queueFamilyIndex, queueIndex, obj});
    *pQueue = obj;
    pthread_mutex_unlock(&g_lock);
}

struct VkShaderModuleCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    size_t codeSize;
    const uint32_t* pCode;
};

struct VkBufferCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkDeviceSize size;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
};

struct VkMemoryAllocateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkDeviceSize allocationSize;
    uint32_t memoryTypeIndex;
};

struct VkMemoryRequirementsAbi {
    VkDeviceSize size;
    VkDeviceSize alignment;
    uint32_t memoryTypeBits;
};

VkResult VKAPI_CALL pnt_vkCreateShaderModule(VkDevice device, const VkShaderModuleCreateInfoAbi* pCreateInfo,
                                             const void*, uint64_t* pShaderModule) {
    if (!device || !pCreateInfo || !pShaderModule || !pCreateInfo->pCode) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_shader_module(dev->remote_handle, pCreateInfo->pCode, static_cast<pntvk::u32>(pCreateInfo->codeSize), handle)) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pShaderModule = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyShaderModule(VkDevice device, uint64_t shaderModule, const void*) {
    if (!device || !shaderModule) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_shader_module(dev->remote_handle, shaderModule);
    }
}

VkResult VKAPI_CALL pnt_vkCreateBuffer(VkDevice device, const VkBufferCreateInfoAbi* pCreateInfo,
                                       const void*, uint64_t* pBuffer) {
    if (!device || !pCreateInfo || !pBuffer) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_buffer(dev->remote_handle, pCreateInfo->size, pCreateInfo->usage, pCreateInfo->sharingMode, handle)) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    *pBuffer = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyBuffer(VkDevice device, uint64_t buffer, const void*) {
    if (!device || !buffer) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_buffer(dev->remote_handle, buffer);
    }
}

void VKAPI_CALL pnt_vkGetBufferMemoryRequirements(VkDevice device, uint64_t buffer,
                                                  VkMemoryRequirementsAbi* pMemoryRequirements) {
    if (!device || !buffer || !pMemoryRequirements) return;
    std::memset(pMemoryRequirements, 0, sizeof(*pMemoryRequirements));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::MemoryRequirementsPayload req{};
    if (c->get_buffer_memory_requirements(dev->remote_handle, buffer, req)) {
        pMemoryRequirements->size = req.size;
        pMemoryRequirements->alignment = req.alignment;
        pMemoryRequirements->memoryTypeBits = req.memory_type_bits;
    }
}

VkResult VKAPI_CALL pnt_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfoAbi* pAllocateInfo,
                                         const void*, uint64_t* pMemory) {
    if (!device || !pAllocateInfo || !pMemory) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->allocate_memory(dev->remote_handle, pAllocateInfo->allocationSize, pAllocateInfo->memoryTypeIndex, 0, handle)) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    *pMemory = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkFreeMemory(VkDevice device, uint64_t memory, const void*) {
    if (!device || !memory) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->free_memory(dev->remote_handle, memory);
    }
}

VkResult VKAPI_CALL pnt_vkBindBufferMemory(VkDevice device, uint64_t buffer, uint64_t memory, VkDeviceSize offset) {
    if (!device || !buffer || !memory) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->bind_buffer_memory(dev->remote_handle, buffer, memory, offset) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

struct VkExtent3DAbi { uint32_t width, height, depth; };
struct VkImageCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t imageType;
    uint32_t format;
    VkExtent3DAbi extent;
    uint32_t mipLevels;
    uint32_t arrayLayers;
    uint32_t samples;
    uint32_t tiling;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
    uint32_t initialLayout;
};

struct VkComponentMappingAbi { uint32_t r, g, b, a; };
struct VkImageSubresourceRangeAbi {
    VkFlags aspectMask;
    uint32_t baseMipLevel;
    uint32_t levelCount;
    uint32_t baseArrayLayer;
    uint32_t layerCount;
};
struct VkImageViewCreateInfoAbi {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint64_t image;
    uint32_t viewType;
    uint32_t format;
    VkComponentMappingAbi components;
    VkImageSubresourceRangeAbi subresourceRange;
};

struct VkFenceCreateInfoAbi { uint32_t sType; const void* pNext; VkFlags flags; };
struct VkCommandPoolCreateInfoAbi { uint32_t sType; const void* pNext; VkFlags flags; uint32_t queueFamilyIndex; };

VkResult VKAPI_CALL pnt_vkCreateImage(VkDevice device, const VkImageCreateInfoAbi* ci, const void*, uint64_t* pImage) {
    if (!device || !ci || !pImage) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateImageReq req{dev->remote_handle, ci->imageType, ci->format, ci->extent.width, ci->extent.height,
                             ci->extent.depth, ci->mipLevels, ci->arrayLayers, ci->samples, ci->tiling, ci->usage,
                             ci->sharingMode, ci->initialLayout};
    pntvk::u64 handle = 0;
    if (!c->create_image(req, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pImage = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyImage(VkDevice device, uint64_t image, const void*) {
    if (!device || !image) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_image(dev->remote_handle, image);
    }
}

void VKAPI_CALL pnt_vkGetImageMemoryRequirements(VkDevice device, uint64_t image, VkMemoryRequirementsAbi* mr) {
    if (!device || !image || !mr) return;
    std::memset(mr, 0, sizeof(*mr));
    pntvk::IcdClient* c = get_client();
    if (!c) return;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::MemoryRequirementsPayload req{};
    if (c->get_image_memory_requirements(dev->remote_handle, image, req)) {
        mr->size = req.size;
        mr->alignment = req.alignment;
        mr->memoryTypeBits = req.memory_type_bits;
    }
}

VkResult VKAPI_CALL pnt_vkBindImageMemory(VkDevice device, uint64_t image, uint64_t memory, VkDeviceSize offset) {
    if (!device || !image || !memory) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->bind_image_memory(dev->remote_handle, image, memory, offset) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VKAPI_CALL pnt_vkCreateImageView(VkDevice device, const VkImageViewCreateInfoAbi* ci, const void*, uint64_t* pView) {
    if (!device || !ci || !pView) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::CreateImageViewReq req{dev->remote_handle, ci->image, ci->viewType, ci->format,
                                 ci->subresourceRange.aspectMask, ci->subresourceRange.baseMipLevel,
                                 ci->subresourceRange.levelCount, ci->subresourceRange.baseArrayLayer,
                                 ci->subresourceRange.layerCount, 0};
    pntvk::u64 handle = 0;
    if (!c->create_image_view(req, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pView = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyImageView(VkDevice device, uint64_t view, const void*) {
    if (!device || !view) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_image_view(dev->remote_handle, view);
    }
}

VkResult VKAPI_CALL pnt_vkCreateFence(VkDevice device, const VkFenceCreateInfoAbi* ci, const void*, uint64_t* pFence) {
    if (!device || !ci || !pFence) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_fence(dev->remote_handle, ci->flags, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pFence = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyFence(VkDevice device, uint64_t fence, const void*) {
    if (!device || !fence) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_fence(dev->remote_handle, fence);
    }
}

VkResult VKAPI_CALL pnt_vkGetFenceStatus(VkDevice device, uint64_t fence) {
    if (!device || !fence) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::i32 res = VK_ERROR_DEVICE_LOST;
    return c->get_fence_status(dev->remote_handle, fence, res) ? res : VK_ERROR_DEVICE_LOST;
}

VkResult VKAPI_CALL pnt_vkWaitForFences(VkDevice device, uint32_t fenceCount, const uint64_t* pFences,
                                        VkBool32 waitAll, uint64_t timeout) {
    if (!device || !fenceCount || !pFences) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    constexpr uint64_t kSlice = 5'000'000;
    const uint64_t start = monotonic_ns();
    for (;;) {
        const uint64_t gone = monotonic_ns() - start;
        uint64_t slice = gone < timeout ? std::min(timeout - gone, kSlice) : 0;
        const bool last = !slice;
        uint32_t signaled = 0;
        for (uint32_t i = 0; i < fenceCount; ++i) {
            pntvk::i32 res = VK_ERROR_DEVICE_LOST;
            if (!c->wait_for_fence(dev->remote_handle, pFences[i], slice, res)) return VK_ERROR_DEVICE_LOST;
            if (res == VK_SUCCESS) {
                if (!waitAll) return VK_SUCCESS;
                ++signaled;
            } else if (res == VK_TIMEOUT) {
                slice = 0;
            } else {
                return res;
            }
        }
        if (signaled == fenceCount) return VK_SUCCESS;
        if (last) return VK_TIMEOUT;
    }
}

VkResult VKAPI_CALL pnt_vkResetFences(VkDevice device, uint32_t fenceCount, const uint64_t* pFences) {
    if (!device || !fenceCount || !pFences) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    for (uint32_t i = 0; i < fenceCount; ++i) {
        if (!c->reset_fence(dev->remote_handle, pFences[i])) return VK_ERROR_INITIALIZATION_FAILED;
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL pnt_vkCreateSemaphore(VkDevice device, const void*, const void*, uint64_t* pSemaphore) {
    if (!device || !pSemaphore) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_semaphore(dev->remote_handle, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pSemaphore = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroySemaphore(VkDevice device, uint64_t semaphore, const void*) {
    if (!device || !semaphore) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_semaphore(dev->remote_handle, semaphore);
    }
}

VkResult VKAPI_CALL pnt_vkCreateCommandPool(VkDevice device, const VkCommandPoolCreateInfoAbi* ci, const void*, uint64_t* pPool) {
    if (!device || !ci || !pPool) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    pntvk::u64 handle = 0;
    if (!c->create_command_pool(dev->remote_handle, ci->queueFamilyIndex, ci->flags, handle)) return VK_ERROR_INITIALIZATION_FAILED;
    *pPool = handle;
    return VK_SUCCESS;
}

void VKAPI_CALL pnt_vkDestroyCommandPool(VkDevice device, uint64_t pool, const void*) {
    if (!device || !pool) return;
    if (pntvk::IcdClient* c = get_client()) {
        auto* dev = reinterpret_cast<DispatchableObject*>(device);
        (void)c->destroy_command_pool(dev->remote_handle, pool);
    }
}

VkResult VKAPI_CALL pnt_vkResetCommandPool(VkDevice device, uint64_t pool, VkFlags flags) {
    if (!device || !pool) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->reset_command_pool(dev->remote_handle, pool, flags) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
}

VkResult VKAPI_CALL pnt_vkDeviceWaitIdle(VkDevice device) {
    if (!device) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* dev = reinterpret_cast<DispatchableObject*>(device);
    return c->device_wait_idle(dev->remote_handle) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}

VkResult VKAPI_CALL pnt_vkQueueWaitIdle(VkQueue queue) {
    if (!queue) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* q = reinterpret_cast<DispatchableObject*>(queue);
    return c->queue_wait_idle(q->remote_handle) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}

VkResult VKAPI_CALL pnt_vkRunTriangleTest(VkPhysicalDevice physicalDevice, pntvk::TriangleTestPayload* pOut) {
    if (!physicalDevice || !pOut) return VK_ERROR_INITIALIZATION_FAILED;
    pntvk::IcdClient* c = get_client();
    if (!c) return VK_ERROR_DEVICE_LOST;
    auto* obj = reinterpret_cast<DispatchableObject*>(physicalDevice);
    if (!c->run_triangle_test(obj->remote_handle, *pOut)) return VK_ERROR_DEVICE_LOST;
    return pOut->ok ? VK_SUCCESS : (pOut->vk_result ? pOut->vk_result : VK_ERROR_INITIALIZATION_FAILED);
}

PFN_vkVoidFunction lookup_proc(const char* name);

PFN_vkVoidFunction VKAPI_CALL pnt_vkGetInstanceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

PFN_vkVoidFunction VKAPI_CALL pnt_vkGetDeviceProcAddr(VkDevice, const char* pName) {
    return lookup_proc(pName);
}

PFN_vkVoidFunction lookup_proc(const char* name) {
    if (!name) return nullptr;
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetInstanceProcAddr);
    if (std::strcmp(name, "vkEnumerateInstanceVersion") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateInstanceVersion);
    if (std::strcmp(name, "vkEnumerateInstanceExtensionProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateInstanceExtensionProperties);
    if (std::strcmp(name, "vkEnumerateDeviceExtensionProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumerateDeviceExtensionProperties);
    if (std::strcmp(name, "vkCreateInstance") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateInstance);
    if (std::strcmp(name, "vkDestroyInstance") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyInstance);
    if (std::strcmp(name, "vkCreateDevice") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateDevice);
    if (std::strcmp(name, "vkDestroyDevice") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyDevice);
    if (std::strcmp(name, "vkGetDeviceQueue") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceQueue);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetDeviceProcAddr);
    if (std::strcmp(name, "vkEnumeratePhysicalDevices") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkEnumeratePhysicalDevices);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceFeatures") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceFeatures);
    if (std::strcmp(name, "vkGetPhysicalDeviceFeatures2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceFeatures2);
    if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceMemoryProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceMemoryProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceQueueFamilyProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties2") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetPhysicalDeviceQueueFamilyProperties2);
    if (std::strcmp(name, "vkCreateShaderModule") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateShaderModule);
    if (std::strcmp(name, "vkDestroyShaderModule") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyShaderModule);
    if (std::strcmp(name, "vkCreateBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateBuffer);
    if (std::strcmp(name, "vkDestroyBuffer") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyBuffer);
    if (std::strcmp(name, "vkGetBufferMemoryRequirements") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetBufferMemoryRequirements);
    if (std::strcmp(name, "vkAllocateMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkAllocateMemory);
    if (std::strcmp(name, "vkFreeMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkFreeMemory);
    if (std::strcmp(name, "vkBindBufferMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBindBufferMemory);
    if (std::strcmp(name, "vkCreateImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateImage);
    if (std::strcmp(name, "vkDestroyImage") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyImage);
    if (std::strcmp(name, "vkGetImageMemoryRequirements") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetImageMemoryRequirements);
    if (std::strcmp(name, "vkBindImageMemory") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkBindImageMemory);
    if (std::strcmp(name, "vkCreateImageView") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateImageView);
    if (std::strcmp(name, "vkDestroyImageView") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyImageView);
    if (std::strcmp(name, "vkCreateFence") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateFence);
    if (std::strcmp(name, "vkDestroyFence") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyFence);
    if (std::strcmp(name, "vkGetFenceStatus") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkGetFenceStatus);
    if (std::strcmp(name, "vkWaitForFences") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkWaitForFences);
    if (std::strcmp(name, "vkResetFences") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkResetFences);
    if (std::strcmp(name, "vkCreateSemaphore") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateSemaphore);
    if (std::strcmp(name, "vkDestroySemaphore") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroySemaphore);
    if (std::strcmp(name, "vkCreateCommandPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkCreateCommandPool);
    if (std::strcmp(name, "vkDestroyCommandPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDestroyCommandPool);
    if (std::strcmp(name, "vkResetCommandPool") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkResetCommandPool);
    if (std::strcmp(name, "vkDeviceWaitIdle") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkDeviceWaitIdle);
    if (std::strcmp(name, "vkQueueWaitIdle") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkQueueWaitIdle);
    if (std::strcmp(name, "vk_pntRunTriangleTest") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(pnt_vkRunTriangleTest);
    return nullptr;
}

}  // namespace

extern "C" {

PLX_EXPORT VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t* pSupportedVersion) {
    if (!pSupportedVersion) return VK_ERROR_OUT_OF_HOST_MEMORY;
    if (*pSupportedVersion > kSupportedIcdVersion) *pSupportedVersion = kSupportedIcdVersion;
    return VK_SUCCESS;
}

PLX_EXPORT PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

PLX_EXPORT PFN_vkVoidFunction VKAPI_CALL vk_icdGetPhysicalDeviceProcAddr(VkInstance, const char* pName) {
    return lookup_proc(pName);
}

}  // extern "C"
