// Mock host Vulkan daemon for Stage 4 end-to-end verification.
// Reuses driver/vulkan/daemon_loop.cpp and server_dispatch.cpp directly, listening on
// --listen <unix_sock_path> with the exact same SOCK_SEQPACKET + SCM_RIGHTS memfd handshake
// as driver/vulkan/main.cpp (libpntvk.so).
#include <fcntl.h>
#include <linux/futex.h>
#include <linux/memfd.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "../../driver/common/vk_protocol.hpp"
#include "../../driver/vulkan/daemon_loop.hpp"
#include "../../driver/vulkan/handle_table.hpp"
#include "../../driver/vulkan/ring.hpp"
#include "../../driver/vulkan/server_dispatch.hpp"

using namespace pntvk;

namespace {

volatile sig_atomic_t g_stop = 0;

void handle_stop(int) {
    g_stop = 1;
}

void wake_all(volatile u32* word) {
    syscall(SYS_futex, word, FUTEX_WAKE, INT32_MAX, nullptr, nullptr, 0);
}

constexpr u32 kApiVersion13 = (1u << 22) | (3u << 12);
constexpr u64 kPhysicalHandle = 1;

struct DeviceObj {
    u64 id = 0;
};

struct ResourceObj {
    u64 owner_device = 0;
    u64 size = 0;
    bool signaled = false;
};

struct MockVulkanDaemon final : ControlHandler, Backend {
    Header* header = nullptr;
    u32 api_version = kApiVersion13;
    u32 next_mem_id = 1;
    HandleTable<DeviceObj> devices;
    HandleTable<ResourceObj> buffers;
    HandleTable<ResourceObj> memories;
    HandleTable<ResourceObj> images;
    HandleTable<ResourceObj> image_views;
    HandleTable<ResourceObj> fences;
    HandleTable<ResourceObj> semaphores;
    HandleTable<ResourceObj> command_pools;
    HandleTable<ResourceObj> shaders;

    static u64 read_handle(const u8* in, u32 in_size) {
        if (in_size < sizeof(u64)) return 0;
        u64 h = 0;
        std::memcpy(&h, in, sizeof(h));
        return h;
    }

    i32 on_query(Op op, const u8* in, u32 in_size, std::vector<u8>& out) override {
        out.clear();
        switch (op) {
        case Op::Ping:
            return 0;
        case Op::GetInstanceVersion: {
            out.resize(sizeof(u32));
            std::memcpy(out.data(), &api_version, sizeof(u32));
            return 0;
        }
        case Op::EnumerateInstanceExtensions: {
            static const char* kExts[] = {
                "VK_KHR_surface",
                "VK_KHR_get_physical_device_properties2",
            };
            out.resize(2 * sizeof(ExtensionPropertyPayload));
            for (size_t i = 0; i < 2; ++i) {
                ExtensionPropertyPayload p{};
                std::strncpy(p.name, kExts[i], sizeof(p.name) - 1);
                p.spec_version = 1;
                std::memcpy(out.data() + i * sizeof(p), &p, sizeof(p));
            }
            return 0;
        }
        case Op::EnumeratePhysicalDevices: {
            u64 h = kPhysicalHandle;
            out.resize(sizeof(h));
            std::memcpy(out.data(), &h, sizeof(h));
            return 0;
        }
        case Op::GetPhysicalDeviceProperties: {
            if (read_handle(in, in_size) != kPhysicalHandle) return -1;
            PhysicalDevicePropsPayload p{};
            p.api_version = kApiVersion13;
            p.driver_version = 1;
            p.vendor_id = 0x5143;
            p.device_id = 0x0001;
            p.device_type = 1;  // VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
            p.max_image_dimension_2d = 16384;
            p.max_bound_descriptor_sets = 8;
            p.max_push_constants_size = 256;
            p.min_uniform_buffer_offset_alignment = 256;
            p.min_storage_buffer_offset_alignment = 256;
            std::strncpy(p.device_name, "PocketLinux Virtual Vulkan GPU", sizeof(p.device_name) - 1);
            for (size_t i = 0; i < sizeof(p.pipeline_cache_uuid); ++i) {
                p.pipeline_cache_uuid[i] = static_cast<u8>(0xA0 + i);
            }
            out.resize(sizeof(p));
            std::memcpy(out.data(), &p, sizeof(p));
            return 0;
        }
        case Op::GetPhysicalDeviceQueueFamilies: {
            if (read_handle(in, in_size) != kPhysicalHandle) return -1;
            QueueFamilyPropsPayload q{};
            q.queue_flags = 0x0F;  // GRAPHICS | COMPUTE | TRANSFER | SPARSE
            q.queue_count = 1;
            q.timestamp_valid_bits = 64;
            q.min_image_transfer_granularity[0] = 1;
            q.min_image_transfer_granularity[1] = 1;
            q.min_image_transfer_granularity[2] = 1;
            out.resize(sizeof(q));
            std::memcpy(out.data(), &q, sizeof(q));
            return 0;
        }
        case Op::GetPhysicalDeviceMemoryProperties: {
            if (read_handle(in, in_size) != kPhysicalHandle) return -1;
            MemoryPropertiesPayload m{};
            m.memory_type_count = 2;
            m.memory_heap_count = 1;
            m.memory_types[0] = {0x01, 0};  // DEVICE_LOCAL
            m.memory_types[1] = {0x07, 0};  // DEVICE_LOCAL | HOST_VISIBLE | HOST_COHERENT
            m.memory_heaps[0] = {2ull << 30, 0x01, 0};
            out.resize(sizeof(m));
            std::memcpy(out.data(), &m, sizeof(m));
            return 0;
        }
        case Op::GetPhysicalDeviceFeatures: {
            if (read_handle(in, in_size) != kPhysicalHandle) return -1;
            PhysicalDeviceFeaturesPayload f{};
            f.bitmask_lo = 0x3ull;
            out.resize(sizeof(f));
            std::memcpy(out.data(), &f, sizeof(f));
            return 0;
        }
        case Op::CreateDevice: {
            if (read_handle(in, in_size) != kPhysicalHandle) return -1;
            auto st = std::make_shared<DeviceObj>();
            u64 h = devices.insert(st);
            if (!h) return -1;
            st->id = h;
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyDevice: {
            u64 dh = read_handle(in, in_size);
            if (!devices.get(dh)) return -1;
            devices.erase(dh);
            return 0;
        }
        case Op::DeviceWaitIdle:
        case Op::QueueWaitIdle:
            return devices.get(read_handle(in, in_size)) ? 0 : -1;
        case Op::RunTriangleTest: {
            if (read_handle(in, in_size) != kPhysicalHandle) return -1;
            TriangleTestPayload t{};
            t.center_rgba[0] = 255;
            t.center_rgba[1] = 0;
            t.center_rgba[2] = 0;
            t.center_rgba[3] = 255;
            t.corner_rgba[0] = 0;
            t.corner_rgba[1] = 0;
            t.corner_rgba[2] = 0;
            t.corner_rgba[3] = 255;
            t.ok = 1;
            t.vk_result = 0;
            out.resize(sizeof(t));
            std::memcpy(out.data(), &t, sizeof(t));
            return 0;
        }
        case Op::CreateShaderModule: {
            if (in_size < sizeof(CreateShaderModuleReq)) return -1;
            CreateShaderModuleReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device)) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            st->size = req.code_size;
            u64 h = shaders.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyShaderModule: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = shaders.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            shaders.erase(req.handle);
            return 0;
        }
        case Op::CreateBuffer: {
            if (in_size < sizeof(CreateBufferReq)) return -1;
            CreateBufferReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device) || !req.size) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            st->size = req.size;
            u64 h = buffers.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyBuffer: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = buffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            buffers.erase(req.handle);
            return 0;
        }
        case Op::GetBufferMemoryRequirements: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = buffers.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            MemoryRequirementsPayload mr{};
            mr.size = (st->size + 255ull) & ~255ull;
            mr.alignment = 256;
            mr.memory_type_bits = 0x3u;
            out.resize(sizeof(mr));
            std::memcpy(out.data(), &mr, sizeof(mr));
            return 0;
        }
        case Op::AllocateMemory: {
            if (in_size < sizeof(AllocateMemoryReq)) return -1;
            AllocateMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device) || !req.size) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            st->size = req.size;
            u64 h = memories.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::FreeMemory: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = memories.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            memories.erase(req.handle);
            return 0;
        }
        case Op::BindBufferMemory: {
            if (in_size < sizeof(BindBufferMemoryReq)) return -1;
            BindBufferMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto b = buffers.get(req.buffer);
            auto m = memories.get(req.memory);
            if (!b || !m || b->owner_device != req.device || m->owner_device != req.device) return -1;
            return 0;
        }
        case Op::CreateImage: {
            if (in_size < sizeof(CreateImageReq)) return -1;
            CreateImageReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device)) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            st->size = static_cast<u64>(req.width) * req.height * 4;
            u64 h = images.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyImage: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = images.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            images.erase(req.handle);
            return 0;
        }
        case Op::GetImageMemoryRequirements: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = images.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            MemoryRequirementsPayload mr{};
            mr.size = (st->size + 4095ull) & ~4095ull;
            mr.alignment = 4096;
            mr.memory_type_bits = 0x3u;
            out.resize(sizeof(mr));
            std::memcpy(out.data(), &mr, sizeof(mr));
            return 0;
        }
        case Op::BindImageMemory: {
            if (in_size < sizeof(BindImageMemoryReq)) return -1;
            BindImageMemoryReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto img = images.get(req.image);
            auto m = memories.get(req.memory);
            if (!img || !m || img->owner_device != req.device || m->owner_device != req.device) return -1;
            return 0;
        }
        case Op::CreateImageView: {
            if (in_size < sizeof(CreateImageViewReq)) return -1;
            CreateImageViewReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device) || !images.get(req.image)) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            u64 h = image_views.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyImageView: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = image_views.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            image_views.erase(req.handle);
            return 0;
        }
        case Op::CreateFence: {
            if (in_size < sizeof(CreateFenceReq)) return -1;
            CreateFenceReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device)) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            st->signaled = (req.flags & 1u) != 0;
            u64 h = fences.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyFence: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            fences.erase(req.handle);
            return 0;
        }
        case Op::GetFenceStatus: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            i32 vk_res = st->signaled ? 0 : 1;  // VK_SUCCESS or VK_NOT_READY
            out.resize(sizeof(vk_res));
            std::memcpy(out.data(), &vk_res, sizeof(vk_res));
            return 0;
        }
        case Op::WaitForFences: {
            if (in_size < sizeof(WaitFenceReq)) return -1;
            WaitFenceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.fence);
            if (!st || st->owner_device != req.device) return -1;
            i32 vk_res = st->signaled ? 0 : 2;  // VK_SUCCESS or VK_TIMEOUT
            out.resize(sizeof(vk_res));
            std::memcpy(out.data(), &vk_res, sizeof(vk_res));
            return 0;
        }
        case Op::ResetFences: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = fences.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            st->signaled = false;
            return 0;
        }
        case Op::CreateSemaphore: {
            u64 dh = read_handle(in, in_size);
            if (!devices.get(dh)) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = dh;
            u64 h = semaphores.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroySemaphore: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = semaphores.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            semaphores.erase(req.handle);
            return 0;
        }
        case Op::CreateCommandPool: {
            if (in_size < sizeof(CreateCommandPoolReq)) return -1;
            CreateCommandPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            if (!devices.get(req.device)) return -1;
            auto st = std::make_shared<ResourceObj>();
            st->owner_device = req.device;
            u64 h = command_pools.insert(std::move(st));
            out.resize(sizeof(u64));
            std::memcpy(out.data(), &h, sizeof(u64));
            return 0;
        }
        case Op::DestroyCommandPool: {
            if (in_size < sizeof(DestroyResourceReq)) return -1;
            DestroyResourceReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_pools.get(req.handle);
            if (!st || st->owner_device != req.device) return -1;
            command_pools.erase(req.handle);
            return 0;
        }
        case Op::ResetCommandPool: {
            if (in_size < sizeof(ResetCommandPoolReq)) return -1;
            ResetCommandPoolReq req{};
            std::memcpy(&req, in, sizeof(req));
            auto st = command_pools.get(req.pool);
            if (!st || st->owner_device != req.device) return -1;
            return 0;
        }
        default:
            return -1;
        }
    }

    bool on_map_memory(u32, u64 size, u32& out_id, int& out_fd) override {
        if (!size || size > kMaxMemoryMapBytes || (size & 0xFFFull) != 0) return false;
        int fd = static_cast<int>(syscall(SYS_memfd_create, "mock-vk-mem", MFD_CLOEXEC));
        if (fd < 0) return false;
        if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
            ::close(fd);
            return false;
        }
        out_id = next_mem_id++;
        out_fd = fd;
        return true;
    }

    bool on_command(const Command& hdr, const u8* payload, u32 size) override {
        if (hdr.op == Op::Ping && size >= sizeof(SerialCmd)) {
            SerialCmd cmd{};
            std::memcpy(&cmd, payload, sizeof(cmd));
            if (header) {
                __atomic_store_n(&header->completed, cmd.serial, __ATOMIC_RELEASE);
                if (__atomic_load_n(&header->waiting, __ATOMIC_ACQUIRE) != 0) wake_all(&header->completed);
            }
        }
        return true;
    }
};

struct ClientSession {
    int ctl_fd = -1;
    int ring_fd = -1;
    void* map = nullptr;
    size_t map_size = 0;
    Header* header = nullptr;
    RingView ring{};
};

void close_session(ClientSession& s) {
    if (s.header) {
        __atomic_store_n(&s.header->lost, 1u, __ATOMIC_RELEASE);
        wake_all(&s.header->completed);
    }
    if (s.map && s.map != MAP_FAILED) munmap(s.map, s.map_size);
    if (s.ring_fd >= 0) ::close(s.ring_fd);
    if (s.ctl_fd >= 0) ::close(s.ctl_fd);
    s = {};
}

bool send_ring_handshake(int ctl_fd, int ring_fd) {
    u32 magic = kEscapeMagic;
    iovec iov{&magic, sizeof(magic)};
    alignas(struct cmsghdr) char ctrl[CMSG_SPACE(sizeof(int))] = {};
    msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctrl;
    msg.msg_controllen = sizeof(ctrl);
    cmsghdr* cm = CMSG_FIRSTHDR(&msg);
    cm->cmsg_level = SOL_SOCKET;
    cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(cm), &ring_fd, sizeof(ring_fd));
    return sendmsg(ctl_fd, &msg, MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(magic));
}

int bind_listen_seqpacket(const std::string& sock_path) {
    ::unlink(sock_path.c_str());
    int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (sock_path.size() < sizeof(addr.sun_path)) {
        std::memcpy(addr.sun_path, sock_path.c_str(), sock_path.size() + 1);
        const socklen_t len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + sock_path.size() + 1);
        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), len) != 0) {
            ::close(fd);
            return -1;
        }
    } else {
        const size_t slash = sock_path.rfind('/');
        if (slash == std::string::npos || slash + 1 >= sock_path.size()) {
            ::close(fd);
            return -1;
        }
        const std::string parent = (slash == 0) ? "/" : sock_path.substr(0, slash);
        const std::string base = sock_path.substr(slash + 1);
        int dfd = ::open(parent.c_str(), O_PATH | O_CLOEXEC);
        if (dfd < 0) {
            ::close(fd);
            return -1;
        }
        const int n = std::snprintf(addr.sun_path, sizeof(addr.sun_path), "/proc/self/fd/%d/%s", dfd, base.c_str());
        if (n <= 0 || static_cast<size_t>(n) >= sizeof(addr.sun_path) ||
            ::bind(fd, reinterpret_cast<sockaddr*>(&addr), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + n + 1)) != 0) {
            ::close(dfd);
            ::close(fd);
            return -1;
        }
        ::close(dfd);
    }
    ::chmod(sock_path.c_str(), 0666);
    if (::listen(fd, 16) != 0) {
        ::close(fd);
        ::unlink(sock_path.c_str());
        return -1;
    }
    return fd;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::strcmp(argv[1], "--probe") == 0) {
        std::puts("gpu PocketLinux Virtual Vulkan GPU\nvulkan 1.3.0\ndevices 1\nok");
        return 0;
    }
    if (argc < 3 || std::strcmp(argv[1], "--listen") != 0) {
        std::fprintf(stderr, "Usage: %s --listen <unix_sock_path> | --probe\n", argv[0]);
        return 2;
    }

    const std::string sock_path = argv[2];
    struct sigaction sa{};
    sa.sa_handler = handle_stop;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGINT, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    int listen_fd = bind_listen_seqpacket(sock_path);
    if (listen_fd < 0) {
        std::perror("mock_vk_daemon bind/listen");
        return 1;
    }

    MockVulkanDaemon daemon;
    const size_t map_size = static_cast<size_t>(kHeaderBytes) + kRingSize;
    std::vector<ClientSession> sessions;
    std::vector<pollfd> pfds;

    while (!g_stop) {
        bool did_work = false;
        for (;;) {
            int cfd = ::accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
            if (cfd < 0) {
                if (errno == EINTR) continue;
                break;
            }
            did_work = true;
            int rfd = static_cast<int>(syscall(SYS_memfd_create, "mock-vk-ring", MFD_CLOEXEC));
            if (rfd < 0 || ftruncate(rfd, static_cast<off_t>(map_size)) != 0) {
                if (rfd >= 0) ::close(rfd);
                ::close(cfd);
                continue;
            }
            void* map = mmap(nullptr, map_size, PROT_READ | PROT_WRITE, MAP_SHARED, rfd, 0);
            if (map == MAP_FAILED) {
                ::close(rfd);
                ::close(cfd);
                continue;
            }
            auto* hdr = reinterpret_cast<Header*>(map);
            std::memset(hdr, 0, kHeaderBytes);
            hdr->version = kProtocolVersion;
            hdr->api_version = daemon.api_version;
            hdr->max_physical_devices = 1;
            __atomic_store_n(&hdr->ready, 1u, __ATOMIC_RELEASE);
            wake_all(&hdr->ready);

            if (!send_ring_handshake(cfd, rfd)) {
                munmap(map, map_size);
                ::close(rfd);
                ::close(cfd);
                continue;
            }
            ClientSession s{};
            s.ctl_fd = cfd;
            s.ring_fd = rfd;
            s.map = map;
            s.map_size = map_size;
            s.header = hdr;
            s.ring = RingView{reinterpret_cast<u8*>(map) + kHeaderBytes, kRingSize, &hdr->head, &hdr->tail};
            sessions.push_back(s);
        }

        for (size_t i = 0; i < sessions.size();) {
            ClientSession& s = sessions[i];
            daemon.header = s.header;
            const int cr = serve_control_once(s.ctl_fd, daemon);
            if (cr > 0) did_work = true;
            bool dead = (cr < 0);
            if (!dead) {
                const DispatchStatus rs = serve_ring_once(*s.header, s.ring, daemon, 64);
                if (rs == DispatchStatus::Ok) did_work = true;
                if (rs == DispatchStatus::Malformed || rs == DispatchStatus::HandlerError) dead = true;
            }
            if (dead) {
                close_session(s);
                sessions.erase(sessions.begin() + static_cast<ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
        daemon.header = nullptr;

        if (!did_work && !g_stop) {
            pfds.clear();
            pfds.push_back({listen_fd, POLLIN, 0});
            for (const auto& s : sessions) pfds.push_back({s.ctl_fd, POLLIN, 0});
            (void)::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), sessions.empty() ? 50 : 2);
        }
    }

    for (auto& s : sessions) close_session(s);
    ::close(listen_fd);
    ::unlink(sock_path.c_str());
    return 0;
}
