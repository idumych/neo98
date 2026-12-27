// SPDX-License-Identifier: GPL-2.0-or-later
// Vulkan 3D for tools/neo98_renku.cpp: the renderer of the Linux hosts
// (tools/host_vulkan.cpp) behind Direct3D, OpenGL, Glide and the DOS
// machine's Voodoo, picked by the Vulkan loader as on Linux (lavapipe in a
// VM, a GPU's driver where there is one). The guest's screen, while the GPU
// holds it, goes straight into the window's GuestView through
// VK_RENKU_surface, as neo98_linux.cpp shows it in its X11 window; anything
// else (no surface, seamless mode, the DOS console, NEO98_VULKAN_PRESENT=copy)
// reads it back into the CPU picture. V\OS (NEO98_VOS) always reads it back.
#pragma once
#include "../src/user.h"
#include "../src/x86_app.h"
#include "host_gpu.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
class BView;
namespace RenkuVulkan
{
class Presenter
{
#ifdef NEO98_WITH_VULKAN
    bool attached = false, enabled = false;

  public:
    // On the machine's thread, before the session starts.
    void Install(BView *view)
    {
        auto *gpu = HostGpu::Install();
        X86::Application::SetGpuBackend(gpu);
        if (!gpu || (getenv("NEO98_VULKAN_PRESENT") && !strcmp(getenv("NEO98_VULKAN_PRESENT"), "copy"))) return;
#if defined(NEO98_VOS)
        // V\OS has no Vulkan surface for a BView: the picture is read back.
        (void)view;
#else
        attached = HostVulkan::AttachView(view);
#endif
        if (!attached) return;
        fprintf(stderr, "NEO98 Vulkan presents into the window\n");
        User::SetHostScanoutProvider(&enabled, [](void *context, const unsigned char *bits, bool read) {
            if (read) { HostVulkan::ReadScanout(bits); return true; }
            return *static_cast<bool *>(context) && HostVulkan::CanPresent(bits);
        });
    }
    // Each frame, before User::Render: whether the window shows the guest's
    // screen itself, as Linux's scanout_enabled.
    void Enable(bool shown) { enabled = attached && shown; }
    bool Attached() const { return attached; }
    // The GPU's picture into the view of view_width x view_height; false
    // when it could not, after which the CPU picture takes over for good.
    bool Present(int view_width, int view_height, int width, int height)
    {
        if (attached && HostVulkan::Present(User::ScanoutBits(), view_width, view_height, width, height)) return true;
        if (attached) fprintf(stderr, "NEO98 Vulkan presentation falls back to CPU image\n");
        Detach();
        return false;
    }
    void Detach()
    {
        if (!attached) return;
        attached = enabled = false;
        User::SetHostScanoutProvider(nullptr, nullptr);
        HostVulkan::Detach();
    }
    ~Presenter() { Detach(); }
#else
  public:
    void Install(BView *) { X86::Application::SetGpuBackend(HostGpu::Install()); }
    void Enable(bool) {}
    bool Attached() const { return false; }
    bool Present(int, int, int, int) { return false; }
    void Detach() {}
#endif
};
} // namespace RenkuVulkan
