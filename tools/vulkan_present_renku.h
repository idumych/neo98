// SPDX-License-Identifier: GPL-2.0-or-later
// Included by tools/vulkan_present.h on Renku OS in place of X11 and the
// Linux dma-buf header: the guest's picture goes into a BView through
// VK_RENKU_surface (RenkuOSPorts #27: Mesa's WSI back end copies each
// presented image into a BBitmap and makes it the view's view bitmap).
#pragma once
#include <sys/ioctl.h>
#include <unistd.h>
// Khronos registered the extension (number 735) as "disabled", so the
// published headers lack it; RenkuOSPorts' vulkan_headers add it as below.
#ifndef VK_RENKU_surface
#define VK_RENKU_surface 1
#define VK_RENKU_SURFACE_EXTENSION_NAME "VK_RENKU_surface"
class BView;
typedef VkFlags VkSurfaceCreateFlagsRENKU;
struct VkSurfaceCreateInfoRENKU
{
    VkStructureType sType;
    const void *pNext;
    VkSurfaceCreateFlagsRENKU flags;
    BView *pView;
};
typedef VkResult(VKAPI_PTR *PFN_vkCreateSurfaceRENKU)(VkInstance, const VkSurfaceCreateInfoRENKU *,
                                                      const VkAllocationCallbacks *, VkSurfaceKHR *);
#define VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU VkStructureType(1000734000)
#endif
// The neo98-kms buffers (Presentation::Buffers) are Linux only; these
// stand-ins let the class compile, and Renku never opens it.
#ifndef DMA_BUF_BASE
#define DMA_BUF_BASE 'b'
#define DMA_BUF_SYNC_WRITE (2 << 0)
#endif
#ifndef _IOW
#define _IOW(type, number, size) (~0ul)
#endif
namespace HostVulkan::Presentation
{
constexpr const char *SurfaceExtension = VK_RENKU_SURFACE_EXTENSION_NAME;
// `display` is the BView; Renku has no window id.
inline VkResult MakeSurface(VkInstance instance, void *display, unsigned long, VkSurfaceKHR *surface)
{
    auto create = PFN_vkCreateSurfaceRENKU(vkGetInstanceProcAddr(instance, "vkCreateSurfaceRENKU"));
    if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkSurfaceCreateInfoRENKU info{VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU, nullptr, 0, static_cast<BView *>(display)};
    return create(instance, &info, nullptr, surface);
}
} // namespace HostVulkan::Presentation
