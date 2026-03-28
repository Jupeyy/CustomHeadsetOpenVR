// Vulkan implicit layer: forces MAILBOX present mode and GPU queue priority HIGH
// for SteamVR extended mode on Linux (NVIDIA + XWayland).
//
// FIFO present mode is broken under XWayland+NVIDIA (blocks ~400ms instead of ~11ms).
// MAILBOX provides non-blocking presents which is what we need.
// GPU priority HIGH reduces contention with the desktop compositor (KWin).

#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <string.h>
#include <stdlib.h>
#include <dlfcn.h>

// Dispatch key: first sizeof(void*) bytes of any dispatchable object
static inline void *get_dispatch_key(const void *obj) {
    return *(void **)obj;
}

// Simple hash map for instance/device dispatch tables
#define MAX_DISPATCH 16

typedef struct {
    void *key;
    PFN_vkGetInstanceProcAddr gipa;
} InstanceDispatch;

typedef struct {
    void *key;
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkCreateSwapchainKHR create_swapchain;
} DeviceDispatch;

static InstanceDispatch g_instance_dispatch[MAX_DISPATCH];
static int g_instance_count = 0;
static DeviceDispatch g_device_dispatch[MAX_DISPATCH];
static int g_device_count = 0;

static InstanceDispatch *get_instance_dispatch(const void *obj) {
    void *key = get_dispatch_key(obj);
    for (int i = 0; i < g_instance_count; i++)
        if (g_instance_dispatch[i].key == key) return &g_instance_dispatch[i];
    return NULL;
}

static DeviceDispatch *get_device_dispatch(const void *obj) {
    void *key = get_dispatch_key(obj);
    for (int i = 0; i < g_device_count; i++)
        if (g_device_dispatch[i].key == key) return &g_device_dispatch[i];
    return NULL;
}

// --- Intercepts ---

static VkResult layer_CreateSwapchainKHR(
    VkDevice device,
    const VkSwapchainCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkSwapchainKHR *pSwapchain)
{
    DeviceDispatch *dd = get_device_dispatch(device);
    if (!dd || !dd->create_swapchain) return VK_ERROR_INITIALIZATION_FAILED;

    VkSwapchainCreateInfoKHR info = *pCreateInfo;
    if (info.presentMode == VK_PRESENT_MODE_FIFO_KHR ||
        info.presentMode == VK_PRESENT_MODE_FIFO_RELAXED_KHR) {
        info.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
    }
    return dd->create_swapchain(device, &info, pAllocator, pSwapchain);
}

static VkResult layer_CreateDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkDevice *pDevice)
{
    // Walk the pNext chain to find the layer linkage
    VkLayerDeviceCreateInfo *layer_info = (VkLayerDeviceCreateInfo *)pCreateInfo->pNext;
    while (layer_info && !(layer_info->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
                           layer_info->function == VK_LAYER_LINK_INFO))
        layer_info = (VkLayerDeviceCreateInfo *)layer_info->pNext;
    if (!layer_info) return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr gipa = layer_info->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr gdpa = layer_info->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    // Advance the chain for the next layer
    layer_info->u.pLayerInfo = layer_info->u.pLayerInfo->pNext;

    // Inject GPU queue priority HIGH via VK_EXT_global_priority
    VkDeviceQueueGlobalPriorityCreateInfoKHR priority_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR,
        .globalPriority = VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR,
    };

    VkDeviceCreateInfo modified_ci = *pCreateInfo;
    VkDeviceQueueCreateInfo *modified_queues = NULL;
    if (pCreateInfo->queueCreateInfoCount > 0) {
        modified_queues = (VkDeviceQueueCreateInfo *)malloc(
            sizeof(VkDeviceQueueCreateInfo) * pCreateInfo->queueCreateInfoCount);
        memcpy(modified_queues, pCreateInfo->pQueueCreateInfos,
               sizeof(VkDeviceQueueCreateInfo) * pCreateInfo->queueCreateInfoCount);
        for (uint32_t i = 0; i < pCreateInfo->queueCreateInfoCount; i++) {
            priority_info.pNext = (void *)modified_queues[i].pNext;
            modified_queues[i].pNext = &priority_info;
        }
        modified_ci.pQueueCreateInfos = modified_queues;
    }

    PFN_vkCreateDevice create_device = (PFN_vkCreateDevice)gipa(VK_NULL_HANDLE, "vkCreateDevice");
    VkResult result = create_device(physicalDevice, &modified_ci, pAllocator, pDevice);
    free(modified_queues);

    if (result == VK_SUCCESS && g_device_count < MAX_DISPATCH) {
        DeviceDispatch *dd = &g_device_dispatch[g_device_count++];
        dd->key = get_dispatch_key(*pDevice);
        dd->gdpa = gdpa;
        dd->create_swapchain = (PFN_vkCreateSwapchainKHR)gdpa(*pDevice, "vkCreateSwapchainKHR");
    }
    return result;
}

static VkResult layer_CreateInstance(
    const VkInstanceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkInstance *pInstance)
{
    VkLayerInstanceCreateInfo *layer_info = (VkLayerInstanceCreateInfo *)pCreateInfo->pNext;
    while (layer_info && !(layer_info->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                           layer_info->function == VK_LAYER_LINK_INFO))
        layer_info = (VkLayerInstanceCreateInfo *)layer_info->pNext;
    if (!layer_info) return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr gipa = layer_info->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    layer_info->u.pLayerInfo = layer_info->u.pLayerInfo->pNext;

    PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    VkResult result = create_instance(pCreateInfo, pAllocator, pInstance);

    if (result == VK_SUCCESS && g_instance_count < MAX_DISPATCH) {
        InstanceDispatch *id = &g_instance_dispatch[g_instance_count++];
        id->key = get_dispatch_key(*pInstance);
        id->gipa = gipa;
    }
    return result;
}

// --- Layer entry points ---

static PFN_vkVoidFunction layer_GetDeviceProcAddr(VkDevice device, const char *pName) {
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0) return (PFN_vkVoidFunction)layer_CreateSwapchainKHR;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)layer_GetDeviceProcAddr;

    DeviceDispatch *dd = get_device_dispatch(device);
    if (dd && dd->gdpa) return dd->gdpa(device, pName);
    return NULL;
}

static PFN_vkVoidFunction layer_GetInstanceProcAddr(VkInstance instance, const char *pName) {
    if (strcmp(pName, "vkCreateInstance") == 0) return (PFN_vkVoidFunction)layer_CreateInstance;
    if (strcmp(pName, "vkCreateDevice") == 0) return (PFN_vkVoidFunction)layer_CreateDevice;
    if (strcmp(pName, "vkGetInstanceProcAddr") == 0) return (PFN_vkVoidFunction)layer_GetInstanceProcAddr;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)layer_GetDeviceProcAddr;
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0) return (PFN_vkVoidFunction)layer_CreateSwapchainKHR;

    InstanceDispatch *id = instance ? get_instance_dispatch(instance) : NULL;
    if (id && id->gipa) return id->gipa(instance, pName);
    return NULL;
}

// Exported negotiation functions
__attribute__((visibility("default")))
VkResult vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *pVersionStruct) {
    pVersionStruct->pfnGetInstanceProcAddr = layer_GetInstanceProcAddr;
    pVersionStruct->pfnGetDeviceProcAddr = layer_GetDeviceProcAddr;
    pVersionStruct->pfnGetPhysicalDeviceProcAddr = NULL;
    pVersionStruct->loaderLayerInterfaceVersion = 2;
    return VK_SUCCESS;
}

__attribute__((visibility("default")))
PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char *pName) {
    return layer_GetInstanceProcAddr(instance, pName);
}

__attribute__((visibility("default")))
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char *pName) {
    return layer_GetDeviceProcAddr(device, pName);
}
