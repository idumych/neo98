// SPDX-License-Identifier: GPL-2.0-or-later
// tools/test_vulkan_present.cpp on Renku OS: the renderer's picture into a
// BView through VK_RENKU_surface (HostVulkan::AttachView), read back from
// the screen with BScreen::GetBitmap. Exact RGB555/RGB888 pixels, no
// readback for presentation, the canvas scaled into the view, resize, the
// CPU lock and detach. Exits 77 without a Vulkan driver that offers the
// surface. Built by tools/renku_app.py.
#include "../src/gpu_backend.h"
#include "../src/win98_display_modes.h"
#include "host_vulkan.h"
#include <Application.h>
#include <Bitmap.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include <OS.h>
#include <cassert>
#include <cstdio>
#include <vector>

static BWindow *window;
static BView *view;

// The view's pixels as the screen shows them, 0xRRGGBB.
static unsigned Pixel(BBitmap *shot, int x, int y)
{
    const auto *row = static_cast<const unsigned char *>(shot->Bits()) + size_t(y) * shot->BytesPerRow();
    return unsigned(row[x * 4 + 2]) << 16 | unsigned(row[x * 4 + 1]) << 8 | row[x * 4];
}
static BBitmap *Shot()
{
    snooze(100000);
    window->Lock();
    window->Activate();
    BRect frame = view->ConvertToScreen(view->Bounds());
    window->Unlock();
    snooze(100000);
    BBitmap *shot = nullptr;
    assert(BScreen().GetBitmap(&shot, false, &frame) == B_OK && shot);
    return shot;
}
static void Resize(float width, float height)
{
    window->Lock();
    window->ResizeTo(width - 1, height - 1);
    window->Unlock();
    snooze(100000);
}

static int Run()
{
    auto *gpu = HostVulkan::Install();
    if (!gpu || !HostVulkan::AttachView(view)) { puts("SKIP: no Vulkan driver with VK_RENKU_surface"); return 77; }
    for (unsigned bits : {16u, 32u})
    {
        std::vector<unsigned char> memory(256 * 256 * (bits / 8), 0xa5);
        Gpu::Surface surface;
        surface.bits = memory.data(); surface.width = surface.height = 256;
        surface.bit_count = bits; surface.pitch = 256 * (bits / 8);
        surface.r_mask = bits == 16 ? 0x7c00 : 0xff0000;
        surface.g_mask = bits == 16 ? 0x3e0 : 0xff00; surface.b_mask = bits == 16 ? 31 : 255;
        Gpu::State state; state.viewport_width = state.viewport_height = 256;
        assert(gpu->Begin(surface, nullptr));
        for (unsigned x = 0; x < 256; ++x) {
            int rect[] = {int(x), 0, int(x + 1), 256};
            unsigned color = 0xff000000 | (x << 16) | ((255 - x) << 8) | (x ^ 0x55);
            gpu->Clear(1, color, 1, 0, rect, 1, state);
        }
        gpu->End();
        assert(HostVulkan::CanPresent(memory.data()));
        assert(HostVulkan::Present(memory.data(), 256, 256));
        for (auto byte : memory) assert(byte == 0xa5); // presentation did not read back
        gpu->Sync(surface, false);
        BBitmap *shot = Shot();
        Win98DisplayModes::Surface reference{memory.data(), 256, 256, surface.pitch, int(bits), nullptr};
        for (int y = 0; y < 256; ++y) for (int x = 0; x < 256; ++x) {
            const auto actual = Pixel(shot, x, y);
            const auto expected = Win98DisplayModes::Pixel(reference, x, y);
            if (actual != expected) fprintf(stderr, "pixel %u-bit %d,%d got=%06x expected=%06x\n", bits, x, y, actual, expected);
            assert(actual == expected);
        }
        delete shot;
        // The canvas the guest publishes (160x120), scaled into the view.
        assert(HostVulkan::Present(memory.data(), 256, 256, 160, 120));
        shot = Shot();
        std::vector<unsigned char> published(160 * 120 * 4);
        Win98DisplayModes::Publish(reference, published.data(), 160, 120, 160 * 4);
        for (int y = 32; y < 224; ++y) for (int x = 0; x < 256; ++x) {
            const int lx = int((x + .5) / 1.6), ly = int((y - 32 + .5) / 1.6);
            const auto *p = published.data() + (ly * 160 + lx) * 4;
            const unsigned expected = (unsigned(p[2]) << 16) | (unsigned(p[1]) << 8) | p[0];
            assert(Pixel(shot, x, y) == expected);
        }
        assert(Pixel(shot, 0, 0) == 0);
        delete shot;
        Resize(320, 240);
        assert(HostVulkan::Present(memory.data(), 320, 240));
        Resize(256, 256);
        assert(HostVulkan::Present(memory.data(), 256, 256));
        gpu->Sync(surface, true);
        assert(!HostVulkan::CanPresent(memory.data()));
        gpu->Release(surface.bits, memory.size());
    }
    HostVulkan::Detach();
    puts("VULKAN PRESENT PASS: exact RGB555/RGB888 pixels, no presentation readback, resize, CPU lock, detach");
    return 0;
}

int main()
{
    BApplication app("application/x-vnd.neo98-test-vulkan-present");
    window = new BWindow(BRect(30, 30, 285, 285), "Vulkan present", B_TITLED_WINDOW, B_NOT_ZOOMABLE);
    view = new BView(window->Bounds(), "surface", B_FOLLOW_ALL, 0);
    window->AddChild(view);
    window->Show();
    static int status = 1;
    thread_id test = spawn_thread([](void *) -> int32 {
        status = Run();
        be_app->PostMessage(B_QUIT_REQUESTED);
        return 0;
    }, "test", B_NORMAL_PRIORITY, nullptr);
    resume_thread(test);
    app.Run();
    status_t ignored;
    wait_for_thread(test, &ignored);
    return status;
}
