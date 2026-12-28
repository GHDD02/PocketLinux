// Guest Vulkan ICD end-to-end test run inside libpocketlinux.so.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int32_t VkResult;
typedef uint32_t VkFlags;
typedef uint32_t VkBool32;
typedef uint64_t VkDeviceSize;
typedef void* VkInstance;
typedef void* VkPhysicalDevice;
typedef void* VkDevice;
typedef void* VkQueue;
typedef void (*PFN_vkVoidFunction)(void);

#define VK_SUCCESS 0
#define ICD_MAGIC 0x01CDC0DEu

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
    struct VkExtent3D minImageTransferGranularity;
};

struct VkQueueFamilyProperties2 {
    uint32_t sType;
    void* pNext;
    struct VkQueueFamilyProperties queueFamilyProperties;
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
    struct VkMemoryType memoryTypes[32];
    uint32_t memoryHeapCount;
    struct VkMemoryHeap memoryHeaps[16];
};

struct VkPhysicalDeviceMemoryProperties2 {
    uint32_t sType;
    void* pNext;
    struct VkPhysicalDeviceMemoryProperties memoryProperties;
};

struct VkPhysicalDeviceFeatures {
    VkBool32 fields[55];
};

struct VkPhysicalDeviceFeatures2 {
    uint32_t sType;
    void* pNext;
    struct VkPhysicalDeviceFeatures features;
};

struct VkPhysicalDeviceProperties {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t deviceType;
    char deviceName[256];
    uint8_t pipelineCacheUUID[16];
    _Alignas(8) uint8_t limits[504];
    uint8_t sparseProperties[20];
};

struct VkPhysicalDeviceProperties2 {
    uint32_t sType;
    void* pNext;
    struct VkPhysicalDeviceProperties properties;
};

struct VkBufferCreateInfo {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    VkDeviceSize size;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t* pQueueFamilyIndices;
};

struct VkMemoryAllocateInfo {
    uint32_t sType;
    const void* pNext;
    VkDeviceSize allocationSize;
    uint32_t memoryTypeIndex;
};

struct VkMemoryRequirements {
    VkDeviceSize size;
    VkDeviceSize alignment;
    uint32_t memoryTypeBits;
};

struct VkFenceCreateInfo {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
};

struct VkCommandPoolCreateInfo {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    uint32_t queueFamilyIndex;
};

struct TriangleTestPayload {
    uint8_t center_rgba[4];
    uint8_t corner_rgba[4];
    uint32_t ok;
    int32_t vk_result;
};

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static uint32_t read_u32_le(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int main(int argc, char** argv) {
    const char* icd_path = (argc > 1) ? argv[1] : "/usr/lib/pocket/libvulkan_pocket.so";
    const char* icd_env = getenv("VK_ICD_FILENAMES");
    CHECK(icd_env && icd_env[0] != '\0', "VK_ICD_FILENAMES must be set when GPU is enabled");

    void* lib = dlopen(icd_path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        fprintf(stderr, "FAIL: dlopen(%s): %s\n", icd_path, dlerror());
        return 1;
    }

    VkResult (*negotiate)(uint32_t*) =
        (VkResult (*)(uint32_t*))dlsym(lib, "vk_icdNegotiateLoaderICDInterfaceVersion");
    PFN_vkVoidFunction (*get_inst_proc)(VkInstance, const char*) =
        (PFN_vkVoidFunction (*)(VkInstance, const char*))dlsym(lib, "vk_icdGetInstanceProcAddr");
    PFN_vkVoidFunction (*get_pd_proc)(VkInstance, const char*) =
        (PFN_vkVoidFunction (*)(VkInstance, const char*))dlsym(lib, "vk_icdGetPhysicalDeviceProcAddr");
    CHECK(negotiate && get_inst_proc && get_pd_proc, "missing required ICD exports");

    uint32_t icd_ver = 7;
    CHECK(negotiate(&icd_ver) == VK_SUCCESS && icd_ver == 5, "ICD version negotiation != 5");

    VkResult (*enum_ver)(uint32_t*) = (VkResult (*)(uint32_t*))get_inst_proc(NULL, "vkEnumerateInstanceVersion");
    VkResult (*enum_inst_ext)(const char*, uint32_t*, struct VkExtensionProperties*) =
        (VkResult (*)(const char*, uint32_t*, struct VkExtensionProperties*))get_inst_proc(NULL, "vkEnumerateInstanceExtensionProperties");
    VkResult (*create_inst)(const void*, const void*, VkInstance*) =
        (VkResult (*)(const void*, const void*, VkInstance*))get_inst_proc(NULL, "vkCreateInstance");
    void (*destroy_inst)(VkInstance, const void*) =
        (void (*)(VkInstance, const void*))get_inst_proc(NULL, "vkDestroyInstance");
    VkResult (*enum_pd)(VkInstance, uint32_t*, VkPhysicalDevice*) =
        (VkResult (*)(VkInstance, uint32_t*, VkPhysicalDevice*))get_inst_proc(NULL, "vkEnumeratePhysicalDevices");
    void (*get_pd_props)(VkPhysicalDevice, struct VkPhysicalDeviceProperties*) =
        (void (*)(VkPhysicalDevice, struct VkPhysicalDeviceProperties*))get_pd_proc(NULL, "vkGetPhysicalDeviceProperties");
    void (*get_pd_props2)(VkPhysicalDevice, struct VkPhysicalDeviceProperties2*) =
        (void (*)(VkPhysicalDevice, struct VkPhysicalDeviceProperties2*))get_pd_proc(NULL, "vkGetPhysicalDeviceProperties2");
    void (*get_pd_qf)(VkPhysicalDevice, uint32_t*, struct VkQueueFamilyProperties*) =
        (void (*)(VkPhysicalDevice, uint32_t*, struct VkQueueFamilyProperties*))get_pd_proc(NULL, "vkGetPhysicalDeviceQueueFamilyProperties");
    void (*get_pd_qf2)(VkPhysicalDevice, uint32_t*, struct VkQueueFamilyProperties2*) =
        (void (*)(VkPhysicalDevice, uint32_t*, struct VkQueueFamilyProperties2*))get_pd_proc(NULL, "vkGetPhysicalDeviceQueueFamilyProperties2");
    void (*get_pd_mem)(VkPhysicalDevice, struct VkPhysicalDeviceMemoryProperties*) =
        (void (*)(VkPhysicalDevice, struct VkPhysicalDeviceMemoryProperties*))get_pd_proc(NULL, "vkGetPhysicalDeviceMemoryProperties");
    void (*get_pd_mem2)(VkPhysicalDevice, struct VkPhysicalDeviceMemoryProperties2*) =
        (void (*)(VkPhysicalDevice, struct VkPhysicalDeviceMemoryProperties2*))get_pd_proc(NULL, "vkGetPhysicalDeviceMemoryProperties2");
    void (*get_pd_feat)(VkPhysicalDevice, struct VkPhysicalDeviceFeatures*) =
        (void (*)(VkPhysicalDevice, struct VkPhysicalDeviceFeatures*))get_pd_proc(NULL, "vkGetPhysicalDeviceFeatures");
    void (*get_pd_feat2)(VkPhysicalDevice, struct VkPhysicalDeviceFeatures2*) =
        (void (*)(VkPhysicalDevice, struct VkPhysicalDeviceFeatures2*))get_pd_proc(NULL, "vkGetPhysicalDeviceFeatures2");
    VkResult (*enum_dev_ext)(VkPhysicalDevice, const char*, uint32_t*, struct VkExtensionProperties*) =
        (VkResult (*)(VkPhysicalDevice, const char*, uint32_t*, struct VkExtensionProperties*))get_pd_proc(NULL, "vkEnumerateDeviceExtensionProperties");
    VkResult (*create_dev)(VkPhysicalDevice, const void*, const void*, VkDevice*) =
        (VkResult (*)(VkPhysicalDevice, const void*, const void*, VkDevice*))get_inst_proc(NULL, "vkCreateDevice");
    void (*destroy_dev)(VkDevice, const void*) =
        (void (*)(VkDevice, const void*))get_inst_proc(NULL, "vkDestroyDevice");
    PFN_vkVoidFunction (*get_dev_proc)(VkDevice, const char*) =
        (PFN_vkVoidFunction (*)(VkDevice, const char*))get_inst_proc(NULL, "vkGetDeviceProcAddr");
    VkResult (*run_tri)(VkPhysicalDevice, struct TriangleTestPayload*) =
        (VkResult (*)(VkPhysicalDevice, struct TriangleTestPayload*))get_inst_proc(NULL, "vk_pntRunTriangleTest");

    CHECK(enum_ver && enum_inst_ext && create_inst && destroy_inst && enum_pd, "missing instance funcs");
    CHECK(get_pd_props && get_pd_props2 && get_pd_qf && get_pd_qf2, "missing physical device props/qf funcs");
    CHECK(get_pd_mem && get_pd_mem2 && get_pd_feat && get_pd_feat2 && enum_dev_ext, "missing mem/feat/ext funcs");
    CHECK(create_dev && destroy_dev && get_dev_proc && run_tri, "missing device/triangle funcs");

    uint32_t api_ver = 0;
    CHECK(enum_ver(&api_ver) == VK_SUCCESS, "vkEnumerateInstanceVersion failed");
    CHECK(api_ver == ((1u << 22) | (3u << 12)), "unexpected api version");

    uint32_t ext_cnt = 0;
    CHECK(enum_inst_ext(NULL, &ext_cnt, NULL) == VK_SUCCESS && ext_cnt >= 2, "expected >=2 instance extensions");
    struct VkExtensionProperties exts[4];
    memset(exts, 0, sizeof(exts));
    uint32_t req_cnt = 4;
    CHECK(enum_inst_ext(NULL, &req_cnt, exts) == VK_SUCCESS && req_cnt >= 2, "enumerate extensions copy failed");

    VkInstance inst = NULL;
    CHECK(create_inst(NULL, NULL, &inst) == VK_SUCCESS && inst != NULL, "vkCreateInstance failed");
    CHECK(*(uintptr_t*)inst == ICD_MAGIC, "instance loader magic mismatch");

    uint32_t pd_cnt = 0;
    CHECK(enum_pd(inst, &pd_cnt, NULL) == VK_SUCCESS && pd_cnt == 1, "expected 1 physical device");
    VkPhysicalDevice pd = NULL;
    CHECK(enum_pd(inst, &pd_cnt, &pd) == VK_SUCCESS && pd != NULL, "enumerate physical device failed");
    CHECK(*(uintptr_t*)pd == ICD_MAGIC, "physical device loader magic mismatch");

    struct VkPhysicalDeviceProperties props;
    memset(&props, 0, sizeof(props));
    get_pd_props(pd, &props);
    CHECK(strcmp(props.deviceName, "PocketLinux Virtual Vulkan GPU") == 0, "unexpected deviceName");
    CHECK(read_u32_le(props.limits + 4) == 16384u, "unexpected maxImageDimension2D");

    struct VkPhysicalDeviceProperties2 props2;
    memset(&props2, 0, sizeof(props2));
    get_pd_props2(pd, &props2);
    CHECK(strcmp(props2.properties.deviceName, "PocketLinux Virtual Vulkan GPU") == 0, "props2 mismatch");
    CHECK(read_u32_le(props2.properties.limits + 4) == 16384u, "props2 maxImageDimension2D mismatch");

    uint32_t qf_cnt = 0;
    get_pd_qf(pd, &qf_cnt, NULL);
    CHECK(qf_cnt == 1, "expected 1 queue family");
    struct VkQueueFamilyProperties qf;
    memset(&qf, 0, sizeof(qf));
    get_pd_qf(pd, &qf_cnt, &qf);
    CHECK((qf.queueFlags & 0x1u) != 0 && qf.queueCount == 1, "queue family flags mismatch");

    struct VkQueueFamilyProperties2 qf2;
    memset(&qf2, 0, sizeof(qf2));
    qf_cnt = 1;
    get_pd_qf2(pd, &qf_cnt, &qf2);
    CHECK((qf2.queueFamilyProperties.queueFlags & 0x1u) != 0, "qf2 mismatch");

    struct VkPhysicalDeviceMemoryProperties mem;
    memset(&mem, 0, sizeof(mem));
    get_pd_mem(pd, &mem);
    CHECK(mem.memoryTypeCount == 2 && mem.memoryHeapCount == 1, "mem props mismatch");

    struct VkPhysicalDeviceMemoryProperties2 mem2;
    memset(&mem2, 0, sizeof(mem2));
    get_pd_mem2(pd, &mem2);
    CHECK(mem2.memoryProperties.memoryTypeCount == 2, "mem2 props mismatch");

    struct VkPhysicalDeviceFeatures feat;
    memset(&feat, 0, sizeof(feat));
    get_pd_feat(pd, &feat);
    CHECK(feat.fields[0] == 1 && feat.fields[1] == 1, "features mismatch");

    struct VkPhysicalDeviceFeatures2 feat2;
    memset(&feat2, 0, sizeof(feat2));
    get_pd_feat2(pd, &feat2);
    CHECK(feat2.features.fields[0] == 1, "features2 mismatch");

    uint32_t dev_ext_cnt = 99;
    CHECK(enum_dev_ext(pd, NULL, &dev_ext_cnt, NULL) == VK_SUCCESS && dev_ext_cnt == 0, "dev ext mismatch");

    VkDevice dev = NULL;
    CHECK(create_dev(pd, NULL, NULL, &dev) == VK_SUCCESS && dev != NULL, "vkCreateDevice failed");

    void (*get_queue)(VkDevice, uint32_t, uint32_t, VkQueue*) =
        (void (*)(VkDevice, uint32_t, uint32_t, VkQueue*))get_dev_proc(dev, "vkGetDeviceQueue");
    VkResult (*create_buf)(VkDevice, const struct VkBufferCreateInfo*, const void*, uint64_t*) =
        (VkResult (*)(VkDevice, const struct VkBufferCreateInfo*, const void*, uint64_t*))get_dev_proc(dev, "vkCreateBuffer");
    void (*destroy_buf)(VkDevice, uint64_t, const void*) =
        (void (*)(VkDevice, uint64_t, const void*))get_dev_proc(dev, "vkDestroyBuffer");
    void (*get_buf_mr)(VkDevice, uint64_t, struct VkMemoryRequirements*) =
        (void (*)(VkDevice, uint64_t, struct VkMemoryRequirements*))get_dev_proc(dev, "vkGetBufferMemoryRequirements");
    VkResult (*alloc_mem)(VkDevice, const struct VkMemoryAllocateInfo*, const void*, uint64_t*) =
        (VkResult (*)(VkDevice, const struct VkMemoryAllocateInfo*, const void*, uint64_t*))get_dev_proc(dev, "vkAllocateMemory");
    void (*free_mem)(VkDevice, uint64_t, const void*) =
        (void (*)(VkDevice, uint64_t, const void*))get_dev_proc(dev, "vkFreeMemory");
    VkResult (*bind_buf_mem)(VkDevice, uint64_t, uint64_t, VkDeviceSize) =
        (VkResult (*)(VkDevice, uint64_t, uint64_t, VkDeviceSize))get_dev_proc(dev, "vkBindBufferMemory");
    VkResult (*create_fence)(VkDevice, const struct VkFenceCreateInfo*, const void*, uint64_t*) =
        (VkResult (*)(VkDevice, const struct VkFenceCreateInfo*, const void*, uint64_t*))get_dev_proc(dev, "vkCreateFence");
    void (*destroy_fence)(VkDevice, uint64_t, const void*) =
        (void (*)(VkDevice, uint64_t, const void*))get_dev_proc(dev, "vkDestroyFence");
    VkResult (*get_fence_st)(VkDevice, uint64_t) =
        (VkResult (*)(VkDevice, uint64_t))get_dev_proc(dev, "vkGetFenceStatus");
    VkResult (*wait_fences)(VkDevice, uint32_t, const uint64_t*, VkBool32, uint64_t) =
        (VkResult (*)(VkDevice, uint32_t, const uint64_t*, VkBool32, uint64_t))get_dev_proc(dev, "vkWaitForFences");
    VkResult (*reset_fences)(VkDevice, uint32_t, const uint64_t*) =
        (VkResult (*)(VkDevice, uint32_t, const uint64_t*))get_dev_proc(dev, "vkResetFences");
    VkResult (*create_sem)(VkDevice, const void*, const void*, uint64_t*) =
        (VkResult (*)(VkDevice, const void*, const void*, uint64_t*))get_dev_proc(dev, "vkCreateSemaphore");
    void (*destroy_sem)(VkDevice, uint64_t, const void*) =
        (void (*)(VkDevice, uint64_t, const void*))get_dev_proc(dev, "vkDestroySemaphore");
    VkResult (*create_pool)(VkDevice, const struct VkCommandPoolCreateInfo*, const void*, uint64_t*) =
        (VkResult (*)(VkDevice, const struct VkCommandPoolCreateInfo*, const void*, uint64_t*))get_dev_proc(dev, "vkCreateCommandPool");
    VkResult (*reset_pool)(VkDevice, uint64_t, VkFlags) =
        (VkResult (*)(VkDevice, uint64_t, VkFlags))get_dev_proc(dev, "vkResetCommandPool");
    void (*destroy_pool)(VkDevice, uint64_t, const void*) =
        (void (*)(VkDevice, uint64_t, const void*))get_dev_proc(dev, "vkDestroyCommandPool");
    VkResult (*dev_idle)(VkDevice) = (VkResult (*)(VkDevice))get_dev_proc(dev, "vkDeviceWaitIdle");
    VkResult (*q_idle)(VkQueue) = (VkResult (*)(VkQueue))get_dev_proc(dev, "vkQueueWaitIdle");

    VkQueue q = NULL;
    get_queue(dev, 0, 0, &q);
    CHECK(q != NULL && *(uintptr_t*)q == ICD_MAGIC, "vkGetDeviceQueue failed");

    struct VkBufferCreateInfo bci = {12, NULL, 0, 4096, 0x10, 0, 0, NULL};
    uint64_t buf = 0;
    CHECK(create_buf(dev, &bci, NULL, &buf) == VK_SUCCESS && buf != 0, "vkCreateBuffer failed");
    struct VkMemoryRequirements mr = {0, 0, 0};
    get_buf_mr(dev, buf, &mr);
    CHECK(mr.size >= 4096 && mr.alignment > 0, "vkGetBufferMemoryRequirements failed");

    struct VkMemoryAllocateInfo mai = {5, NULL, mr.size, 1};
    uint64_t mem_h = 0;
    CHECK(alloc_mem(dev, &mai, NULL, &mem_h) == VK_SUCCESS && mem_h != 0, "vkAllocateMemory failed");
    CHECK(bind_buf_mem(dev, buf, mem_h, 0) == VK_SUCCESS, "vkBindBufferMemory failed");
    destroy_buf(dev, buf, NULL);
    free_mem(dev, mem_h, NULL);

    struct VkFenceCreateInfo fci = {8, NULL, 1};  // SIGNALED
    uint64_t fence = 0;
    CHECK(create_fence(dev, &fci, NULL, &fence) == VK_SUCCESS && fence != 0, "vkCreateFence failed");
    CHECK(get_fence_st(dev, fence) == VK_SUCCESS, "vkGetFenceStatus != VK_SUCCESS");
    CHECK(wait_fences(dev, 1, &fence, 1, 50000000ull) == VK_SUCCESS, "vkWaitForFences failed");
    CHECK(reset_fences(dev, 1, &fence) == VK_SUCCESS, "vkResetFences failed");
    CHECK(get_fence_st(dev, fence) == 1, "vkGetFenceStatus after reset != VK_NOT_READY");
    destroy_fence(dev, fence, NULL);

    uint64_t sem = 0;
    CHECK(create_sem(dev, NULL, NULL, &sem) == VK_SUCCESS && sem != 0, "vkCreateSemaphore failed");
    destroy_sem(dev, sem, NULL);

    struct VkCommandPoolCreateInfo cpci = {39, NULL, 0, 0};
    uint64_t pool = 0;
    CHECK(create_pool(dev, &cpci, NULL, &pool) == VK_SUCCESS && pool != 0, "vkCreateCommandPool failed");
    CHECK(reset_pool(dev, pool, 0) == VK_SUCCESS, "vkResetCommandPool failed");
    destroy_pool(dev, pool, NULL);

    CHECK(dev_idle(dev) == VK_SUCCESS, "vkDeviceWaitIdle failed");
    CHECK(q_idle(q) == VK_SUCCESS, "vkQueueWaitIdle failed");

    struct TriangleTestPayload tri;
    memset(&tri, 0, sizeof(tri));
    CHECK(run_tri(pd, &tri) == VK_SUCCESS && tri.ok == 1, "vk_pntRunTriangleTest failed");
    CHECK(tri.center_rgba[0] == 255 && tri.center_rgba[1] == 0 && tri.center_rgba[2] == 0 && tri.center_rgba[3] == 255,
          "triangle center pixel mismatch");
    CHECK(tri.corner_rgba[0] == 0 && tri.corner_rgba[1] == 0 && tri.corner_rgba[2] == 0 && tri.corner_rgba[3] == 255,
          "triangle corner pixel mismatch");

    destroy_dev(dev, NULL);
    destroy_inst(inst, NULL);
    dlclose(lib);
    printf("VK_ICD_PASS icd=%s gpu=%s\n", icd_env, props.deviceName);
    fflush(stdout);
    return 0;
}
