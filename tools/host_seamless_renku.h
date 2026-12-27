// SPDX-License-Identifier: GPL-2.0-or-later
// The seamless view of the Renku host (--seamless): every top-level window of
// the guest becomes a BWindow of its own, without a border, at the place and
// size Windows gives it; Windows' own desktop is not shown. It is the X11 form
// of tools/host_seamless_linux.h on the BeAPI: tools/host_seamless.h collects
// the windows (Collect, Plan) and cuts their pictures (ComposeItem), and this
// file keeps a BWindow for each.
//
// The guest's screen is the Renku screen, pixel for pixel, so a point of a
// BWindow on the screen is the same point of the guest's. Windows draws the
// frames, title bars and menus; a window moves and changes size the way it
// does on Win98, by its title bar and its edges, and the BWindow follows.
// From the Renku side: activating a BWindow (a click, Deskbar) activates the
// guest's window, Deskbar minimizes and restores it, and B_QUIT_REQUESTED
// (Deskbar's "Close", hey) closes it with WM_CLOSE. The guest's foreground
// window becomes the active BWindow.
//
// Threads: the machine's thread alone touches the runtime. It makes, moves,
// fills and quits the BWindows, each with the window locked; the windows'
// threads hand the keyboard and the mouse over through a Sink (the host's
// input queue) and what happened to a window through Pump.
//
// shortcut: left out from the Linux form: the drag outline of a move without
// "show window contents" (a BWindow has no shape), pointer trails, the
// shell's desktop icons (--seamless-icons), the program's own Deskbar icon
// per window (LinuxDock), the single-layer form (--seamless-layer) and
// warping the pointer for SetCursorPos.
#pragma once
#include "host_input_renku.h"
#include "host_menu_renku.h"
#include "host_seamless.h"
#include <Bitmap.h>
#include <Cursor.h>
#include <Messenger.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

namespace RenkuSeamless
{
// Where the windows' input goes: the host's queue for the machine.
struct Sink
{
    std::function<void(int usage, bool down, bool num_lock)> key;
    std::function<void(unsigned usb_modifiers)> modifiers;
    std::function<void(int x, int y, unsigned buttons)> mouse; // guest screen pixels
    std::function<void(int delta)> wheel;                      // Windows' sign: away from the person
    std::function<void()> release;                             // keys and buttons up
};

// What happened to a BWindow, for the machine's thread.
struct Event
{
    enum Kind { Activated, Deactivated, Close, Minimize, Restore } kind;
    unsigned guest;
};
struct Events
{
    std::mutex lock;
    std::deque<Event> queue;
    void Post(Event event)
    {
        std::lock_guard<std::mutex> hold(lock);
        queue.push_back(event);
    }
};

class ItemView final : public BView
{
  public:
    ItemView(BRect frame, const Sink &sink) : BView(frame, "guest", B_FOLLOW_ALL, B_WILL_DRAW), sink(sink)
    {
        SetViewColor(B_TRANSPARENT_COLOR);
    }
    std::unique_ptr<BBitmap> bitmap;
    void Draw(BRect) override
    {
        if (bitmap) DrawBitmap(bitmap.get(), BPoint(0, 0));
        else { SetHighColor(0, 0, 0); FillRect(Bounds()); }
    }
    // A press keeps the mouse until it is let go, wherever it goes: Windows
    // moves and sizes its windows, and drags, with the button held.
    void MouseDown(BPoint where) override
    {
        SetMouseEventMask(B_POINTER_EVENTS, B_NO_POINTER_HISTORY);
        Pointer(where);
    }
    void MouseMoved(BPoint where, uint32, const BMessage *) override { Pointer(where); }
    void MouseUp(BPoint where) override { Pointer(where); }
    void MessageReceived(BMessage *message) override
    {
        if (message->what == B_MOUSE_WHEEL_CHANGED)
        {
            // Renku counts a turn towards the person as positive, Windows away from them.
            if (const float delta = message->GetFloat("be:wheel_delta_y", 0)) sink.wheel(-int(delta));
            return;
        }
        BView::MessageReceived(message);
    }

  private:
    const Sink &sink;
    void Pointer(BPoint where)
    {
        uint32 held = 0;
        if (const BMessage *message = Window()->CurrentMessage()) held = uint32(message->GetInt32("buttons", 0));
        const BPoint screen = ConvertToScreen(where);
        sink.mouse(int(floorf(screen.x)), int(floorf(screen.y)), held & 7);
    }
};

class ItemWindow final : public BWindow
{
  public:
    // `listed`: a window with a button on Win98's taskbar, here a normal
    // window that Deskbar lists. `owner`: the BWindow of the guest window
    // that owns this one (a dialog stays above it). Neither: a menu, a
    // tooltip or a list of a combo box, which floats and never takes the
    // keyboard.
    ItemWindow(BRect frame, const char *title, unsigned guest, bool listed, ItemWindow *owner, const Sink &sink,
               Events &events)
        : BWindow(frame, title, B_NO_BORDER_WINDOW_LOOK,
                  listed ? B_NORMAL_WINDOW_FEEL : owner ? B_FLOATING_SUBSET_WINDOW_FEEL : B_FLOATING_APP_WINDOW_FEEL,
                  B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_WILL_ACCEPT_FIRST_CLICK | B_ASYNCHRONOUS_CONTROLS |
                      (listed || owner ? 0 : B_AVOID_FOCUS)),
          guest(guest), sink(sink), events(events)
    {
        // Command (Alt) belongs to Windows here; only Quit keeps its key.
        for (const char key : {'W', 'X', 'C', 'V', 'A'}) RemoveShortcut(key, B_COMMAND_KEY);
        view = new ItemView(Bounds(), sink);
        AddChild(view);
        if (owner && !listed) AddToSubset(owner);
    }
    const unsigned guest;
    ItemView *view = nullptr;
    bool host_minimizing = false; // Minimize comes from the guest, not from Renku
    bool minimized = false;       // as last asked, before the server has done it
    bool guest_minimized = false; // as the guest showed it last

    // Keys go to Windows whatever Command does in the system, except Quit
    // and Seamless, as in the main window of tools/neo98_renku.cpp.
    void DispatchMessage(BMessage *message, BHandler *target) override
    {
        const auto *states = static_cast<const uint8 *>(nullptr);
        ssize_t size = 0;
        switch (message->what)
        {
        case B_KEY_DOWN:
        case B_UNMAPPED_KEY_DOWN:
        case B_KEY_UP:
        case B_UNMAPPED_KEY_UP:
        {
            const int32 key = message->GetInt32("key", 0);
            const bool down = message->what == B_KEY_DOWN || message->what == B_UNMAPPED_KEY_DOWN;
            if (down && (message->GetInt32("modifiers", 0) & B_COMMAND_KEY) && key == 0x27) break; // Q
            // Command+Shift+S, View > Seamless: the way back to the main window.
            if ((message->GetInt32("modifiers", 0) & (B_COMMAND_KEY | B_SHIFT_KEY)) == (B_COMMAND_KEY | B_SHIFT_KEY) &&
                key == 0x3d)
            {
                if (down) HostMenu::Post({HostMenu::Action::Seamless});
                return;
            }
            if (const unsigned usage = HostInputRenku::Usage(key))
                sink.key(int(usage), down, (modifiers() & B_NUM_LOCK) != 0);
            return;
        }
        case B_MODIFIERS_CHANGED:
            if (message->FindData("states", B_UINT8_TYPE, (const void **)&states, &size) == B_OK && size >= 16)
            {
                for (const uint8 key : HostInputRenku::Modifiers)
                    if (HostInputRenku::Down(states, key) != HostInputRenku::Down(last_states, key))
                        sink.key(int(HostInputRenku::Usage(key)), HostInputRenku::Down(states, key),
                                 (message->GetInt32("modifiers", 0) & B_NUM_LOCK) != 0);
                memcpy(last_states, states, 16);
                sink.modifiers(HostInputRenku::UsbModifiers(states));
            }
            return;
        }
        BWindow::DispatchMessage(message, target);
    }
    void WindowActivated(bool active) override
    {
        // Keys held when the window lost the keyboard go up for Windows.
        if (!active) { sink.release(); memset(last_states, 0, sizeof last_states); }
        else if (minimized) return; // Renku passes the activation on as it minimizes
        events.Post({active ? Event::Activated : Event::Deactivated, guest});
    }
    void Minimize(bool minimize) override
    {
        if (!host_minimizing) events.Post({minimize ? Event::Minimize : Event::Restore, guest});
        minimized = minimize;
        BWindow::Minimize(minimize);
    }
    // The guest's window closes as its own close box would close it; this
    // BWindow goes when the guest's does.
    bool QuitRequested() override
    {
        events.Post({Event::Close, guest});
        return false;
    }

  private:
    const Sink &sink;
    Events &events;
    uint8 last_states[16] = {};
};

class Seamless
{
  public:
    explicit Seamless(Sink sink) : sink(std::move(sink)) {}
    ~Seamless() { Close(); }

    // The guest's screen as the Renku screen, before the session starts:
    // Windows starts in its size, and without the taskbar its maximized
    // windows take all of it (--seamless-taskbar keeps the taskbar).
    static BRect Area() { return BScreen().Frame(); }
    static void Prepare(bool taskbar)
    {
        const BRect area = Area();
        X86::Application::SetHostDisplay(int(area.Width()) + 1, int(area.Height()) + 1, false);
        X86::Application::SetHostWorkArea(!taskbar);
    }
    // The view is shown while Windows has the desktop at the size of the
    // screen: not while a program has the display to itself or a DOS
    // window fills it, and not before the mode has changed.
    static bool Fits(int width, int height)
    {
        const BRect area = Area();
        return width == int(area.Width()) + 1 && height == int(area.Height()) + 1 && !User::ScreenModeActive() &&
               !User::ExclusiveMode();
    }
    bool Shown() const { return shown; }
    // No guest window has a BWindow: nothing to click for Shift+Alt+S.
    bool Empty() const { return windows.empty(); }

    // What the windows did, given to the guest. Machine thread.
    void Pump()
    {
        std::deque<Event> taken;
        {
            std::lock_guard<std::mutex> hold(events.lock);
            taken.swap(events.queue);
        }
        for (const auto &event : taken)
        {
            const unsigned h = event.guest;
            if (getenv("NEO98_SEAMLESS_TRACE"))
                fprintf(stderr, "NEO98 seamless event %s hwnd=%x\n",
                        (const char *[]){"activated", "deactivated", "close", "minimize", "restore"}[event.kind], h);
            switch (event.kind)
            {
            case Event::Activated:
                focused = h;
                order.clear(); // stacked again after the guest's answer
                X86::Application::HostActivation(true);
                // Deskbar brings back a minimized window by activating it.
                if (User::Style(h) & 0x20000000u) User::PostMessage(h, 0x112, 0xf120, 0); // SC_RESTORE
                X86::Application::RequestForeground(h);
                break;
            case Event::Deactivated:
                // Another of the windows may have been activated first.
                if (focused == h) { focused = 0; X86::Application::HostActivation(false); }
                break;
            case Event::Close: User::PostMessage(h, 0x10, 0, 0); break; // WM_CLOSE
            case Event::Minimize: User::PostMessage(h, 0x112, 0xf020, 0); break; // SC_MINIMIZE
            case Event::Restore: User::PostMessage(h, 0x112, 0xf120, 0); break;
            }
        }
    }

    // The BWindows after the guest's windows: made, moved, filled, titled,
    // minimized and quit. `main` is the host's own window, hidden while the
    // view is shown. Machine thread.
    void Present(const BMessenger &main, const unsigned char *pixels, bool changed, bool taskbar)
    {
        if (!shown) Show(main, true);
        shown = true;
        // Without the taskbar the shell's tray is not drawn, does not clip
        // and takes no clicks; it would lie over the bottom of the windows.
        User::SetHostHiddenWindow(taskbar ? 0 : User::FindWindow("Shell_TrayWnd", nullptr));
        HostSeamless::View view;
        view.taskbar = taskbar;
        view.pixels = pixels;
        view.now = unsigned(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count());
        view.trace = getenv("NEO98_SEAMLESS_TRACE") != nullptr;
        HostSeamless::Collect(mask, view);
        HostSeamless::Plan(mask, items);
        std::map<unsigned, bool> present;
        for (auto item : items)
        {
            if (item.through && !item.minimized) continue; // the pointer and the drag outline
            if (!item.minimized) item.frame = HostSeamless::Clipped(item.frame, mask.width, mask.height);
            if (!item.minimized && (item.frame.Empty() || item.rects.empty())) continue;
            auto found = windows.find(item.id);
            if (item.minimized)
            {
                // Its BWindow goes to Deskbar's list of minimized windows.
                if (found == windows.end()) continue;
                present[item.id] = true;
                Minimized(found->second, true);
                continue;
            }
            present[item.id] = true;
            const int w = item.frame.right - item.frame.left, h = item.frame.bottom - item.frame.top;
            const BRect frame(item.frame.left, item.frame.top, item.frame.right - 1, item.frame.bottom - 1);
            const bool fresh = found == windows.end();
            if (fresh)
            {
                const auto owner = windows.find(User::Owner(item.id));
                auto *window = new ItemWindow(frame, item.title.empty() ? "Neo98" : item.title.c_str(), item.id,
                                              item.listed, owner == windows.end() ? nullptr : owner->second, sink,
                                              events);
                found = windows.emplace(item.id, window).first;
                fprintf(stderr, "NEO98 seamless create hwnd=%x listed=%d owner=%x title=%s\n", item.id,
                        item.listed ? 1 : 0, User::Owner(item.id), item.title.c_str());
            }
            ItemWindow *window = found->second;
            Minimized(window, false);
            if (!window->Lock()) continue;
            if (window->Frame().LeftTop() != frame.LeftTop()) window->MoveTo(frame.LeftTop());
            const bool resized = !window->view->bitmap || window->view->bitmap->Bounds() != BRect(0, 0, w - 1, h - 1);
            if (resized)
            {
                window->ResizeTo(w - 1, h - 1);
                window->view->bitmap.reset(new BBitmap(BRect(0, 0, w - 1, h - 1), B_RGB32));
            }
            if (item.title != window->Title() && !item.title.empty()) window->SetTitle(item.title.c_str());
            if (changed || resized || fresh)
            {
                HostSeamless::ComposeItem(item, pixels, mask.width, mask.height, picture);
                BBitmap &bitmap = *window->view->bitmap;
                auto *bits = static_cast<uint8 *>(bitmap.Bits());
                for (int row = 0; row < h; ++row)
                    memcpy(bits + size_t(row) * bitmap.BytesPerRow(), &picture[size_t(row) * w], size_t(w) * 4);
                window->view->Invalidate();
            }
            if (fresh && cursor) window->view->SetViewCursor(cursor.get());
            if (fresh) window->Show();
            window->Unlock();
        }
        for (auto it = windows.begin(); it != windows.end();)
            if (!present.count(it->first) && User::IsWindow(it->first) && (User::Style(it->first) & 0x20000000u))
            {
                // Minimized and hidden (the shell's ARW_HIDE): its BWindow
                // stays in Deskbar's list of minimized windows.
                Minimized(it->second, true);
                ++it;
            }
            else if (!present.count(it->first) && Waiting(it->first)) ++it; // shown again, not painted yet
            else if (!present.count(it->first))
            {
                fprintf(stderr, "NEO98 seamless close hwnd=%x\n", it->first);
                if (focused == it->first) focused = 0;
                Quit(it->second);
                it = windows.erase(it);
            }
            else ++it;
        // The guest's foreground window is the active BWindow.
        const unsigned selected = User::GetForegroundWindow();
        if (selected != foreground)
        {
            foreground = selected;
            const auto found = windows.find(selected);
            // Not one Renku minimized: Activate would show it again while
            // the guest still holds it in front, before it heard of it.
            if (found != windows.end() && !found->second->minimized && found->second->Lock())
            {
                found->second->Activate(true);
                found->second->Unlock();
            }
        }
        // And the BWindows lie in the guest's order: one activated on the
        // Renku side that the guest did not bring to the front (or not
        // yet) goes back behind the windows that cover it there.
        std::vector<unsigned> stack;
        // Only the normal windows: the floating ones keep above them anyway,
        // and one sent behind a floating window loses the keyboard; nor the
        // minimized ones, which SendBehind would show again.
        for (const auto &item : items)
            if (!item.minimized && windows.count(item.id) && windows[item.id]->Feel() == B_NORMAL_WINDOW_FEEL &&
                !windows[item.id]->minimized)
                stack.push_back(item.id);
        if (stack != order)
        {
            order = stack;
            for (size_t i = 1; i < stack.size(); ++i)
            {
                ItemWindow *window = windows[stack[i]];
                if (window->Lock())
                {
                    window->SendBehind(windows[stack[i - 1]]);
                    window->Unlock();
                }
            }
        }
        Pointer();
    }

    // Back to the host's own window: a program took the whole display, or
    // the session ends. Machine thread.
    bool Hide(const BMessenger &main)
    {
        if (!shown) return false;
        Close();
        Show(main, false);
        return true;
    }
    void Close()
    {
        for (auto &entry : windows) Quit(entry.second);
        windows.clear();
        items.clear();
        mask = {};
        order.clear();
        if (shown) User::SetHostHiddenWindow(0);
        shown = false;
        foreground = focused = 0;
        cursor_handle = ~0u;
        cursor_pixels.clear();
    }

  private:
    Sink sink;
    Events events;
    std::map<unsigned, ItemWindow *> windows;
    HostSeamless::Mask mask;
    std::vector<HostSeamless::Item> items;
    std::vector<unsigned> picture;
    std::vector<unsigned> order; // the guest's windows with a BWindow, front to back, as last stacked
    unsigned foreground = 0, focused = 0;
    bool shown = false;
    std::unique_ptr<BCursor> cursor;
    unsigned cursor_handle = ~0u;
    bool cursor_shown = false;
    std::vector<unsigned> cursor_pixels;

    static void Quit(ItemWindow *window)
    {
        // Quit restores a minimized window first: the guest's is not told.
        if (window->Lock()) { window->host_minimizing = true; window->Quit(); }
    }
    // The guest minimized or restored the window.
    bool Waiting(unsigned h) const
    {
        const auto seen = mask.seen.find(h);
        return seen != mask.seen.end() && seen->second.waiting;
    }
    // Only a change on the guest's side counts: a window Renku has just
    // minimized is not restored before the guest has heard of it.
    static void Minimized(ItemWindow *window, bool minimized)
    {
        if (window->guest_minimized == minimized) return;
        window->guest_minimized = minimized;
        if (!window->Lock()) return;
        if (window->minimized != minimized)
        {
            window->host_minimizing = true;
            window->Minimize(minimized);
            window->host_minimizing = false;
        }
        window->Unlock();
    }
    // The host's window hides while the guest's windows are its own, and
    // comes back with the desktop.
    static void Show(const BMessenger &main, bool seamless)
    {
        BLooper *looper = nullptr;
        main.Target(&looper);
        auto *window = dynamic_cast<BWindow *>(looper);
        if (!window || !window->Lock()) return;
        if (seamless && !window->IsHidden()) window->Hide();
        else if (!seamless && window->IsHidden()) window->Show();
        window->Unlock();
    }
    // The pointer is Renku's, with the guest's picture: USER draws none into
    // the frame here (tools/neo98_renku.cpp).
    void Pointer()
    {
        unsigned identifier = 0, handle = 0, argb[128 * 128];
        int w = 0, h = 0, hot_x = 0, hot_y = 0;
        const bool visible = X86::Application::HostPointer(identifier, handle, w, h, hot_x, hot_y, argb, 128 * 128) &&
                             w > 0 && h > 0 && w <= 128 && h <= 128;
        std::vector<unsigned> pixels;
        if (visible) pixels.assign(argb, argb + w * h);
        if (cursor && visible == cursor_shown && handle == cursor_handle && pixels == cursor_pixels) return;
        cursor_shown = visible;
        cursor_handle = handle;
        cursor_pixels = pixels;
        if (!visible) cursor.reset(new BCursor(B_CURSOR_ID_NO_CURSOR));
        else
        {
            // ARGB words are B_RGBA32 in memory.
            BBitmap bitmap(BRect(0, 0, w - 1, h - 1), B_RGBA32);
            for (int row = 0; row < h; ++row)
                memcpy(static_cast<uint8 *>(bitmap.Bits()) + size_t(row) * bitmap.BytesPerRow(), &pixels[size_t(row) * w],
                       size_t(w) * 4);
            cursor.reset(new BCursor(&bitmap, BPoint(std::clamp(hot_x, 0, w - 1), std::clamp(hot_y, 0, h - 1))));
        }
        for (auto &entry : windows)
            if (entry.second->Lock())
            {
                entry.second->view->SetViewCursor(cursor.get());
                entry.second->Unlock();
            }
    }
};
} // namespace RenkuSeamless
