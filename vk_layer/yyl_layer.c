#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <string.h>
#include <stdlib.h>

static PFN_vkGetInstanceProcAddr g_next_gipa;
static PFN_vkGetDeviceProcAddr g_next_gdpa;
static PFN_vkGetPhysicalDeviceMemoryProperties g_next_gpdmp;
static PFN_vkGetPhysicalDeviceMemoryProperties2 g_next_gpdmp2;
static PFN_vkEnumerateDeviceExtensionProperties g_next_gdext;

static int env_on(const char *name)
{
    const char *v = getenv(name);
    return v && v[0] && strcmp(v, "0") != 0;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL yyl_gipa(VkInstance instance, const char *name);
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL yyl_gdpa(VkDevice device, const char *name);
static VKAPI_ATTR VkResult VKAPI_CALL yyl_create_instance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkInstance *pInstance);
static VKAPI_ATTR VkResult VKAPI_CALL yyl_create_device(VkPhysicalDevice gpu, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkDevice *pDevice);

static int yyl_is_hidden_ext(const char *n)
{
    return !strcmp(n, "VK_KHR_buffer_device_address") ||
           !strcmp(n, "VK_EXT_buffer_device_address");
}

static VKAPI_ATTR VkResult VKAPI_CALL yyl_gdext(VkPhysicalDevice gpu, const char *layer, uint32_t *count, VkExtensionProperties *props)
{
    if (!env_on("YYL_LAYER_HIDE_BDA") || layer || !g_next_gdext)
        return g_next_gdext(gpu, layer, count, props);
    if (props == NULL) {
        uint32_t n = 0;
        VkResult r = g_next_gdext(gpu, layer, &n, NULL);
        if (r != VK_SUCCESS) return r;
        if (n == 0 || n > 100000) { *count = 0; return VK_SUCCESS; }
        VkExtensionProperties *tmp = (VkExtensionProperties *)malloc(sizeof(*tmp) * n);
        if (!tmp) return VK_ERROR_OUT_OF_HOST_MEMORY;
        r = g_next_gdext(gpu, layer, &n, tmp);
        if (r != VK_SUCCESS) { free(tmp); return r; }
        uint32_t kept = 0;
        for (uint32_t i = 0; i < n; ++i)
            if (!yyl_is_hidden_ext(tmp[i].extensionName)) ++kept;
        free(tmp);
        *count = kept;
        return VK_SUCCESS;
    } else {
        VkResult r = g_next_gdext(gpu, layer, count, props);
        if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
        uint32_t kept = 0;
        for (uint32_t i = 0; i < *count; ++i)
            if (!yyl_is_hidden_ext(props[i].extensionName)) { if (kept != i) props[kept] = props[i]; ++kept; }
        *count = kept;
        return VK_SUCCESS;
    }
}

static VKAPI_ATTR void VKAPI_CALL yyl_cmd_reset_query_pool(VkCommandBuffer cb, VkQueryPool qp, uint32_t first, uint32_t count);
static VKAPI_ATTR void VKAPI_CALL yyl_gpdmp(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties *p);
static VKAPI_ATTR void VKAPI_CALL yyl_gpdmp2(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties2 *p);
static VKAPI_ATTR VkResult VKAPI_CALL yyl_gdext(VkPhysicalDevice gpu, const char *layer, uint32_t *count, VkExtensionProperties *props);

static void yyl_alter_props(VkPhysicalDeviceMemoryProperties *p)
{
    if (!env_on("YYL_LAYER_MEM")) return;
    for (uint32_t i = 0; i < p->memoryTypeCount; ++i) {
        VkMemoryPropertyFlags f = p->memoryTypes[i].propertyFlags;
        if ((f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            !(f & VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) {
            p->memoryTypes[i].propertyFlags =
                f & ~(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
    }
}

static VKAPI_ATTR void VKAPI_CALL yyl_gpdmp(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties *p)
{
    if (g_next_gpdmp) g_next_gpdmp(gpu, p);
    yyl_alter_props(p);
}

static VKAPI_ATTR void VKAPI_CALL yyl_gpdmp2(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties2 *p)
{
    if (g_next_gpdmp2) g_next_gpdmp2(gpu, p);
    yyl_alter_props(&p->memoryProperties);
}

static VKAPI_ATTR void VKAPI_CALL yyl_cmd_reset_query_pool(VkCommandBuffer cb, VkQueryPool qp, uint32_t first, uint32_t count)
{
    (void)cb; (void)qp; (void)first; (void)count;
}

static VKAPI_ATTR VkResult VKAPI_CALL yyl_create_instance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkInstance *pInstance)
{
    const VkLayerInstanceCreateInfo *chain = (const VkLayerInstanceCreateInfo *)ci->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (const VkLayerInstanceCreateInfo *)chain->pNext;
    if (!chain) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr fpNextGIPA = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    ((VkLayerInstanceCreateInfo *)chain)->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateInstance fpCreate = (PFN_vkCreateInstance)fpNextGIPA(NULL, "vkCreateInstance");
    if (!fpCreate) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult res = fpCreate(ci, alloc, pInstance);
    if (res == VK_SUCCESS) {
        g_next_gipa = fpNextGIPA;
        g_next_gdext = (PFN_vkEnumerateDeviceExtensionProperties)fpNextGIPA(*pInstance, "vkEnumerateDeviceExtensionProperties");
        g_next_gpdmp = (PFN_vkGetPhysicalDeviceMemoryProperties)fpNextGIPA(*pInstance, "vkGetPhysicalDeviceMemoryProperties");
        g_next_gpdmp2 = (PFN_vkGetPhysicalDeviceMemoryProperties2)fpNextGIPA(*pInstance, "vkGetPhysicalDeviceMemoryProperties2");
        if (!g_next_gpdmp2)
            g_next_gpdmp2 = (PFN_vkGetPhysicalDeviceMemoryProperties2)fpNextGIPA(*pInstance, "vkGetPhysicalDeviceMemoryProperties2KHR");
    }
    return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL yyl_create_device(VkPhysicalDevice gpu, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkDevice *pDevice)
{
    const VkLayerDeviceCreateInfo *chain = (const VkLayerDeviceCreateInfo *)ci->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && chain->function == VK_LAYER_LINK_INFO))
        chain = (const VkLayerDeviceCreateInfo *)chain->pNext;
    if (!chain) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr fpNextGIPA = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr fpNextGDPA = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    ((VkLayerDeviceCreateInfo *)chain)->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateDevice fpCreateDevice = (PFN_vkCreateDevice)fpNextGIPA(NULL, "vkCreateDevice");
    if (!fpCreateDevice) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult res = fpCreateDevice(gpu, ci, alloc, pDevice);
    if (res == VK_SUCCESS) g_next_gdpa = fpNextGDPA;
    return res;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL yyl_gipa(VkInstance instance, const char *name)
{
    if (!strcmp(name, "vkCreateInstance")) return (PFN_vkVoidFunction)yyl_create_instance;
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)yyl_gipa;
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)yyl_gdpa;
    if (!strcmp(name, "vkCreateDevice")) return (PFN_vkVoidFunction)yyl_create_device;
    if (!strcmp(name, "vkGetPhysicalDeviceMemoryProperties")) return (PFN_vkVoidFunction)yyl_gpdmp;
    if (!strcmp(name, "vkEnumerateDeviceExtensionProperties")) return (PFN_vkVoidFunction)yyl_gdext;
    if (!strcmp(name, "vkGetPhysicalDeviceMemoryProperties2") || !strcmp(name, "vkGetPhysicalDeviceMemoryProperties2KHR"))
        return (PFN_vkVoidFunction)yyl_gpdmp2;
    if (g_next_gipa) return g_next_gipa(instance, name);
    return NULL;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL yyl_gdpa(VkDevice device, const char *name)
{
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)yyl_gdpa;
    if (env_on("YYL_LAYER_RESET") && !strcmp(name, "vkCmdResetQueryPool"))
        return (PFN_vkVoidFunction)yyl_cmd_reset_query_pool;
    if (g_next_gdpa) return g_next_gdpa(device, name);
    return NULL;
}

__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *pName)
{
    return yyl_gipa(instance, pName);
}

__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *pName)
{
    return yyl_gdpa(device, pName);
}

__attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *pVersionStruct)
{
    if (!pVersionStruct || pVersionStruct->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (pVersionStruct->loaderLayerInterfaceVersion > CURRENT_LOADER_LAYER_INTERFACE_VERSION)
        pVersionStruct->loaderLayerInterfaceVersion = CURRENT_LOADER_LAYER_INTERFACE_VERSION;
    pVersionStruct->pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
    pVersionStruct->pfnGetDeviceProcAddr = vkGetDeviceProcAddr;
    pVersionStruct->pfnGetPhysicalDeviceProcAddr = NULL;
    return VK_SUCCESS;
}
