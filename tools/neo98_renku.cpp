// SPDX-License-Identifier: GPL-2.0-or-later
// The graphical host of Renku OS (a Haiku fork): a BApplication with one
// window, a menu bar and a view that shows the guest's screen, in the place of
// the SDL window and GTK shell of tools/neo98_linux.cpp. The machine runs on
// a thread of its own, as on Linux in its main loop: it alone touches the
// runtime. The window's thread queues keys, the mouse and menu requests for it
// (tools/host_menu_renku.h) and draws the frames it hands over.
//
// shortcut: left out for now, as the first native host:
// Vulkan/3D, game machines and saved states, the setup assistant, the DOS
// machine, the clipboard, updates, cameras and the microphone.
#define private public
#include "../src/x86_app.h"
#undef private
#include "../src/usb_keys.h"
#include "guest_screen_scale.h"
#include "host_audio_renku.h"
#include "host_input_renku.h"
#include "host_menu_renku.h"
#include "host_seamless_renku.h"
#include "linux_session.h"
#include "host_cd_image.h"
#include <AboutWindow.h>
#include <Application.h>
#include <Bitmap.h>
#include <Cursor.h>
#include <Entry.h>
#include <FilePanel.h>
#include <FindDirectory.h>
#include <Menu.h>
#include <MenuBar.h>
#include <MenuItem.h>
#include <Path.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include <image.h>
#include <algorithm>
#include <atomic>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

namespace
{
constexpr const char *AppSignature = "application/x-vnd.neo98";
enum : uint32
{
    FrameReady = 'nfrm',   // the machine has a new frame
    StartFailed = 'nfal',  // "text": why Windows did not start
    MenuChoice = 'nmnu',   // "action" (HostMenu::Action), "value"
    PanelChoice = 'npnl',  // refs of a file panel, "action"
    MachineFolder = 'nmch', // refs of the folder of Windows 98
    ChooseMachine = 'ncho',
    PauseShown = 'npau',   // "paused"
    MachineEnded = 'nend',
};

// What the window's thread hands to the machine's.
struct Input
{
    enum Kind { Key, Modifiers, Mouse, Wheel, Release } kind;
    int a = 0, b = 0, c = 0;
};
struct Shared
{
    std::mutex lock;
    std::deque<Input> input;
    std::vector<uint32_t> frame;
    int width = 0, height = 0;
    std::atomic<bool> frame_pending{false}, machine_running{false};
    std::atomic<bool> pointer_in_guest{false}; // the pointer is over the guest's screen
} shared;
void Queue(Input input)
{
    std::lock_guard<std::mutex> hold(shared.lock);
    shared.input.push_back(input);
}

std::string SettingsFolder()
{
    BPath path;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &path, true) != B_OK) return {};
    path.Append("Neo98");
    create_directory(path.Path(), 0755);
    return path.Path();
}
// The folder of Windows 98, as `machine-path` in the settings folder holds it
// (the Linux package keeps the same file in ~/.config/neo98).
std::string MachinePath()
{
    std::ifstream file(SettingsFolder() + "/machine-path");
    std::string line;
    std::getline(file, line);
    return line;
}
std::string Executable()
{
    image_info info;
    int32 cookie = 0;
    while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK)
        if (info.type == B_APP_IMAGE) return info.name;
    return {};
}

struct SessionEnd
{
    bool requested = false;
    unsigned flags = 0, code = 0;
};
void EndSession(void *context, X86::Application &, unsigned flags, unsigned code)
{
    auto &end = *static_cast<SessionEnd *>(context);
    end.requested = true;
    end.flags = flags;
    end.code = code;
}
// As in tools/neo98_linux.cpp: a host file by its guest path on a drive of `roots`.
std::string GuestPath(const std::string &path, const std::map<char, std::string> &roots)
{
    char real[PATH_MAX];
    if (!realpath(path.c_str(), real)) return {};
    const std::filesystem::path absolute(real);
    for (const auto &drive : roots)
    {
        char root[PATH_MAX];
        if (!realpath(drive.second.c_str(), root)) continue;
        const auto relative = absolute.lexically_relative(root);
        if (relative.empty() || *relative.begin() == "..") continue;
        std::string guest = std::string(1, drive.first) + ":\\" + HostVolume::ToGuest(relative.string());
        std::replace(guest.begin(), guest.end(), '/', '\\');
        return guest;
    }
    return {};
}

// What the session wrote to stderr while it started: the reason, should it
// refuse, for the alert. It still reaches stderr.
class Capture
{
    int saved = -1;
    FILE *file = nullptr;
  public:
    Capture()
    {
        fflush(stderr);
        file = tmpfile();
        if (file) { saved = dup(2); dup2(fileno(file), 2); }
    }
    std::string End()
    {
        if (!file) return {};
        fflush(stderr);
        dup2(saved, 2);
        close(saved);
        std::string text;
        rewind(file);
        char buffer[4096];
        for (size_t got; (got = fread(buffer, 1, sizeof buffer, file)) > 0;) text.append(buffer, got);
        fclose(file);
        file = nullptr;
        fputs(text.c_str(), stderr);
        return text;
    }
    ~Capture() { End(); }
};

struct Arguments
{
    int argc;
    char **argv;
    LinuxHost::Options options;
    BMessenger window;
    bool restart = false;
    std::vector<std::string> restart_arguments;
};

// The machine: the session of tools/linux_session.h and the loop of
// tools/neo98_linux.cpp, without what this host leaves out.
int32 RunMachine(void *data)
{
    auto &arguments = *static_cast<Arguments *>(data);
    const auto &options = arguments.options;
    static HostAudio::Device audio;
    audio.Install();
    if (options.seamless) RenkuSeamless::Seamless::Prepare(options.seamless_taskbar);
    else
    {
        // The desktop size that fills the screen is a mode like any other.
        const BRect screen = BScreen().Frame();
        X86::Application::OfferHostScreen(int(screen.Width()) + 1, int(screen.Height()) + 1);
    }
    static SessionEnd session_end;
    X86::Application::SetSessionEndHook(&session_end, EndSession);
    LinuxHost::Session session(arguments.argc, arguments.argv, options);
    // A folder that is not there gets that said, not the session's "could not lock".
    if (const auto scan = HostVolume::Scan(arguments.argc, arguments.argv); !scan.ram)
        if (const char *root = scan.drive_c ? scan.drive_c : HostVolume::DefaultDriveC(); !std::filesystem::is_directory(root))
        {
            BMessage failed(StartFailed);
            failed.AddString("text", (std::string("The folder for drive C: (") + root + ") does not exist.").c_str());
            arguments.window.SendMessage(&failed);
            return 1;
        }
    Capture capture;
    const bool started = session.Start(true);
    const std::string why = capture.End();
    if (!started)
    {
        if (session.forwarded) { be_app->PostMessage(B_QUIT_REQUESTED); return 0; }
        BMessage failed(StartFailed);
        failed.AddString("text", why.c_str());
        arguments.window.SendMessage(&failed);
        return 1;
    }
    shared.machine_running = true;
    if (options.command.empty() && !strcasecmp(options.exe.c_str(), "C:\\WINDOWS\\EXPLORER.EXE"))
        session.app->PlayStartupSound();
    const auto mounted = HostVolume::Scan(arguments.argc, arguments.argv);
    std::map<char, std::string> roots{{'C', mounted.drive_c ? mounted.drive_c : HostVolume::DefaultDriveC()}};
    std::unique_ptr<HostCdImage::Image> cd;
    std::vector<std::unique_ptr<HostVolume::Drive>> drives;
    std::string added_drive_d;
    std::map<char, std::string> changed_cdroms;
    char cdrom_letter = 0;
    for (unsigned i = 0; i < mounted.count; ++i)
        if (mounted.extra[i].directory)
        {
            roots[mounted.extra[i].letter] = mounted.extra[i].directory;
            if (mounted.extra[i].cdrom) cdrom_letter = mounted.extra[i].letter;
        }
    const unsigned language = HostKeymap::Language();
    // --seamless: the guest's windows as BWindows of their own (tools/host_seamless_renku.h).
    RenkuSeamless::Seamless seamless({[](int usage, bool down, bool num) { Queue({Input::Key, usage, down, num}); },
                                      [](unsigned usb) { Queue({Input::Modifiers, int(usb)}); },
                                      [](int x, int y, unsigned held) { Queue({Input::Mouse, x, y, int(held)}); },
                                      [](int delta) { Queue({Input::Wheel, delta}); }, [] { Queue({Input::Release}); }});
    bool seamless_dirty = true;
    std::map<unsigned, UsbKeys::Key> held; // by USB usage
    unsigned buttons = 0;
    bool running = true, reboot = false, exitwindows = false, paused = false;
    unsigned long long last_hash = 0, last_serial = ~0ull;
    const void *last_console = nullptr;
    int last_width = 0, last_height = 0;
    auto last_present = std::chrono::steady_clock::now();
    const auto pause = [&](bool value) {
        if (paused == value) return;
        paused = value;
        X86::Application::PauseMachine(value);
        BMessage shown(PauseShown);
        shown.AddBool("paused", value);
        arguments.window.SendMessage(&shown);
    };
    const auto release = [&] {
        for (const auto &key : held) session.app->RawKey(key.second.vk, 0, false, key.second.scan, key.second.extended);
        held.clear();
        session.app->KeyboardModifiers(0);
    };
    const auto map_host_file = [&](const std::string &path, std::string &guest) {
        guest = GuestPath(path, roots);
        if (!guest.empty()) return true;
        char real[PATH_MAX];
        if (!realpath(path.c_str(), real)) return false;
        const auto parent = std::filesystem::path(real).parent_path().string();
        for (char letter = 'F'; letter <= 'Z'; ++letter)
            if (!Volume::Mounted(letter))
            {
                auto drive = std::make_unique<HostVolume::Drive>();
                if (!drive->Open(parent.c_str(), true, "HOST")) return false;
                Volume::Mount(letter, drive.get(), Volume::Fixed, true);
                roots[letter] = parent;
                drives.push_back(std::move(drive));
                session.app->ChangeMedium(letter);
                guest = GuestPath(path, roots);
                return !guest.empty();
            }
        return false;
    };
    while (running && !session.Finished())
    {
        std::deque<Input> input;
        {
            std::lock_guard<std::mutex> hold(shared.lock);
            input.swap(shared.input);
        }
        for (const auto &event : input)
        {
            if (paused) continue;
            if (event.kind == Input::Key)
            {
                const auto key = UsbKeys::Map(unsigned(event.a), language, event.c);
                if (!key.vk) continue;
                if (event.b) held[unsigned(event.a)] = key;
                else held.erase(unsigned(event.a));
                session.app->RawKey(key.vk, 0, event.b, key.scan, key.extended);
            }
            else if (event.kind == Input::Modifiers)
                session.app->KeyboardModifiers(unsigned(event.a));
            else if (event.kind == Input::Release)
            {
                release();
                buttons = 0;
                session.app->MouseButtons(session.app->mouse_x, session.app->mouse_y, 0);
            }
            else if (event.kind == Input::Mouse)
            {
                int x = event.a, y = event.b, guest_width = 0, guest_height = 0, depth = 0;
                User::ScreenMode(guest_width, guest_height, depth);
                GuestScreenScale::CanvasToGuest(x, y, guest_width, guest_height, last_width, last_height);
                buttons = unsigned(event.c);
                session.app->MouseButtons(x, y, buttons);
            }
            else if (event.kind == Input::Wheel)
                session.app->MouseWheel(event.a);
        }
        seamless.Pump();
        HostMenu::Request request;
        while (HostMenu::Next(request))
        {
            using Action = HostMenu::Action;
            if (request.action == Action::Quit) running = false;
            else if (request.action == Action::Reboot) { reboot = true; running = false; }
            else if (request.action == Action::Pause) pause(!paused);
            else if (request.action == Action::CtrlAltDelete) X86::Application::RequestCtrlAltDelete();
            else if (request.action == Action::Report) session.Report("host-request");
            else if (request.action == Action::Open)
            {
                std::string guest;
                if (map_host_file(request.path, guest)) X86::Application::RequestOpen(guest.c_str());
                else HostMenu::Notice("Open program", "Neo98 could not reach the file from Windows.", B_WARNING_ALERT);
            }
            else if (request.action == Action::ChooseDriveD)
            {
                auto drive = std::make_unique<HostVolume::Drive>();
                if (!drive->Open(request.path.c_str(), true, "HOST"))
                {
                    HostMenu::Notice("Drive D:", "Neo98 could not use the folder as drive D:.", B_WARNING_ALERT);
                    continue;
                }
                CdAudio::Stop('D');
                CdAudio::Insert('D', nullptr);
                Volume::Mount('D', drive.get(), Volume::Fixed, true);
                drives.push_back(std::move(drive));
                roots['D'] = added_drive_d = request.path;
                if (cdrom_letter == 'D') { cdrom_letter = 0; changed_cdroms['D'].clear(); }
                session.app->ChangeMedium('D');
            }
            else if (request.action == Action::InsertCdrom)
            {
                const char letter = cdrom_letter ? cdrom_letter : 'E';
                if (Volume::Mounted(letter) && !cdrom_letter)
                {
                    HostMenu::Notice("CD-ROM", "Drive E: is already in use.", B_WARNING_ALERT);
                    continue;
                }
                std::string error;
                auto image = std::make_unique<HostCdImage::Image>();
                auto folder = std::make_unique<HostVolume::Drive>();
                CdAudio::Stop(letter);
                CdAudio::Insert(letter, nullptr);
                if (std::filesystem::is_directory(request.path) && folder->Open(request.path.c_str(), false, "CDROM"))
                {
                    Volume::Mount(letter, folder.get(), Volume::Cdrom, false);
                    cd.reset();
                    drives.push_back(std::move(folder));
                    roots[letter] = request.path;
                }
                else if (image->Open(request.path.c_str(), error))
                {
                    Volume::Mount(letter, nullptr, Volume::Cdrom, false);
                    cd = std::move(image);
                    Volume::Mount(letter, cd.get(), Volume::Cdrom, false);
                    CdAudio::Insert(letter, cd.get());
                    roots.erase(letter);
                }
                else
                {
                    HostMenu::Notice("CD-ROM", error.c_str(), B_WARNING_ALERT);
                    continue;
                }
                cdrom_letter = letter;
                changed_cdroms[letter] = request.path;
                session.app->ChangeMedium(letter);
            }
            else if (request.action == Action::EjectCdrom && cdrom_letter)
            {
                CdAudio::Stop(cdrom_letter);
                CdAudio::Insert(cdrom_letter, nullptr);
                Volume::Mount(cdrom_letter, nullptr, Volume::Cdrom, false);
                session.app->ChangeMedium(cdrom_letter);
                cd.reset();
                roots.erase(cdrom_letter);
                changed_cdroms[cdrom_letter].clear();
                cdrom_letter = 0;
            }
        }
        // Windows draws its pointer into its screen while the host's is hidden
        // over it (GuestView), as on Linux; off by default in User.
        User::ShowPointer(shared.pointer_in_guest && !last_console && !seamless.Shown());
        if (!paused) session.app->Pump(8);
        // Windows ended: by ExitWindowsEx (the hook) or with its shell, as on Linux.
        unsigned end_flags = 0, end_code = 0;
        if (session_end.requested || (session.app->Status() == X86::Application::Exited &&
                                      X86::Application::SessionCommitted(end_flags, end_code)))
        {
            const unsigned flags = session_end.requested ? session_end.flags : end_flags;
            reboot = exitwindows = !(flags & 9) || (flags & 2);
            running = false;
        }
        bool dirty = User::Render();
        int width = 0, height = 0;
        User::PixelsSize(width, height);
        dirty |= last_serial != User::FrameSerial();
        last_serial = User::FrameSerial();
        const auto *pixels = reinterpret_cast<const uint32_t *>(session.app->ConsolePixels());
        dirty |= pixels != last_console || (pixels && last_hash != session.app->ConsoleFrameHash());
        last_hash = session.app->ConsoleFrameHash();
        last_console = pixels;
        if (pixels && !User::DisplayPower()) { width = 800; height = 600; }
        if (!pixels && !User::DeferScreenRead()) pixels = reinterpret_cast<const uint32_t *>(User::Pixels());
        dirty |= width != last_width || height != last_height;
        last_width = width;
        last_height = height;
        const auto now = std::chrono::steady_clock::now();
        if (options.seamless && pixels && !last_console && RenkuSeamless::Seamless::Fits(width, height))
        {
            seamless_dirty |= dirty;
            if (now - last_present >= std::chrono::milliseconds(16))
            {
                seamless.Present(arguments.window, reinterpret_cast<const unsigned char *>(pixels), seamless_dirty,
                                 options.seamless_taskbar);
                seamless_dirty = false;
                last_present = now;
            }
            dirty = false;
        }
        else if (seamless.Hide(arguments.window)) dirty = seamless_dirty = true;
        if (dirty && pixels && width > 0 && height > 0 && now - last_present >= std::chrono::milliseconds(16))
        {
            {
                std::lock_guard<std::mutex> hold(shared.lock);
                shared.frame.assign(pixels, pixels + size_t(width) * height);
                shared.width = width;
                shared.height = height;
            }
            if (!shared.frame_pending.exchange(true)) arguments.window.SendMessage(FrameReady);
            last_present = now;
        }
        if (paused || !session.app->SystemRunnable()) snooze(1000);
    }
    pause(false);
    release();
    seamless.Close();
    shared.machine_running = false;
    if (session.app->Status() == X86::Application::Failed) fprintf(stderr, "%s\n", session.app->Error());
    if (reboot)
    {
        // The next machine starts from the drive and the registry's journal,
        // with the drives chosen in the menu, as on Linux.
        if (exitwindows) X86::Application::SystemExitHives();
        Files::System().Flush();
        Registry::Flush();
        auto &again = arguments.restart_arguments;
        for (int i = 0; i < arguments.argc; ++i)
        {
            const char *argument = arguments.argv[i];
            if ((!strcmp(argument, "--drive") && !added_drive_d.empty() && i + 1 < arguments.argc &&
                 HostVolume::Fold(arguments.argv[i + 1][0]) == 'D') ||
                (!strcmp(argument, "--cdrom") && i + 1 < arguments.argc && !changed_cdroms.empty()))
            { ++i; continue; }
            again.emplace_back(argument);
        }
        if (!added_drive_d.empty()) again.insert(again.end(), {"--drive", "D=" + added_drive_d});
        for (const auto &medium : changed_cdroms)
            if (!medium.second.empty()) again.insert(again.end(), {"--cdrom", std::string(1, medium.first) + "=" + medium.second});
        arguments.restart = true;
    }
    session.Stop();
    BMessage ended(MachineEnded);
    arguments.window.SendMessage(&ended);
    return 0;
}

class GuestView final : public BView
{
  public:
    GuestView(BRect frame) : BView(frame, "guest", B_FOLLOW_ALL, B_WILL_DRAW | B_FRAME_EVENTS)
    {
        SetViewColor(B_TRANSPARENT_COLOR);
        SetHighColor(0, 0, 0);
        SetEventMask(B_POINTER_EVENTS, 0);
    }
    std::unique_ptr<BBitmap> bitmap;
    void Draw(BRect) override
    {
        if (bitmap) DrawBitmap(bitmap.get(), bitmap->Bounds(), Bounds(), B_FILTER_BITMAP_BILINEAR);
        else FillRect(Bounds());
    }
    // The guest draws its own pointer into its screen; the host's would cover it.
    void MouseMoved(BPoint where, uint32 transit, const BMessage *) override
    {
        static const BCursor none(B_CURSOR_ID_NO_CURSOR);
        // Once there is a screen: the view keeps the cursor it is given,
        // and the pointer may well be inside already when the first frame comes.
        if (bitmap && !cursor_hidden) { SetViewCursor(&none); cursor_hidden = true; }
        if (transit == B_ENTERED_VIEW || transit == B_INSIDE_VIEW) shared.pointer_in_guest = true;
        else if (transit == B_EXITED_VIEW || transit == B_OUTSIDE_VIEW) shared.pointer_in_guest = false;
        Pointer(where);
    }
    void MouseDown(BPoint where) override { MakeFocus(); Pointer(where); }
    void MouseUp(BPoint where) override { Pointer(where); }
    void MessageReceived(BMessage *message) override
    {
        if (message->what == B_MOUSE_WHEEL_CHANGED)
        {
            // Renku counts a turn towards the person as positive, Windows away from them.
            const float delta = message->GetFloat("be:wheel_delta_y", 0);
            if (delta) Queue({Input::Wheel, -int(delta)});
            return;
        }
        BView::MessageReceived(message);
    }

  private:
    bool cursor_hidden = false;
    void Pointer(BPoint where)
    {
        if (!bitmap) return;
        uint32 held = 0;
        if (const BMessage *message = Window()->CurrentMessage()) held = uint32(message->GetInt32("buttons", 0));
        const BRect canvas = bitmap->Bounds(), view = Bounds();
        const int x = int(where.x * (canvas.Width() + 1) / (view.Width() + 1));
        const int y = int(where.y * (canvas.Height() + 1) / (view.Height() + 1));
        Queue({Input::Mouse, x, y, int(held & 7)});
    }
};

class MainWindow final : public BWindow
{
  public:
    MainWindow(Arguments &arguments)
        : BWindow(BRect(0, 0, 639, 479), "Neo98", B_TITLED_WINDOW, B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS),
          arguments(arguments)
    {
        // Command (Alt) belongs to Windows here; only Quit keeps its key.
        for (const char key : {'W', 'X', 'C', 'V', 'A'}) RemoveShortcut(key, B_COMMAND_KEY);
        auto *bar = new BMenuBar(BRect(0, 0, 0, 0), "menu bar");
        auto *file = new BMenu("File");
        file->AddItem(Item("Open program" B_UTF8_ELLIPSIS, HostMenu::Action::Open));
        file->AddSeparatorItem();
        file->AddItem(new BMenuItem("Quit", new BMessage(B_QUIT_REQUESTED), 'Q'));
        bar->AddItem(file);
        auto *machine = new BMenu("Machine");
        machine->AddItem(Item("Send Ctrl+Alt+Delete", HostMenu::Action::CtrlAltDelete));
        machine->AddItem(pause_item = Item("Pause", HostMenu::Action::Pause));
        machine->AddSeparatorItem();
        machine->AddItem(Item("Restart", HostMenu::Action::Reboot));
        machine->AddItem(Item("Write crash report", HostMenu::Action::Report));
        bar->AddItem(machine);
        auto *drives = new BMenu("Drives");
        drives->AddItem(Item("Mount ISO or folder as CD-ROM" B_UTF8_ELLIPSIS, HostMenu::Action::InsertCdrom));
        drives->AddItem(Item("Eject CD-ROM", HostMenu::Action::EjectCdrom));
        drives->AddSeparatorItem();
        drives->AddItem(Item("Choose drive D:" B_UTF8_ELLIPSIS, HostMenu::Action::ChooseDriveD));
        bar->AddItem(drives);
        auto *help = new BMenu("Help");
        auto *about = new BMenuItem("About Neo98" B_UTF8_ELLIPSIS, new BMessage(B_ABOUT_REQUESTED));
        about->SetTarget(be_app);
        help->AddItem(about);
        bar->AddItem(help);
        AddChild(bar);
        bar->ResizeToPreferred();
        bar_height = bar->Bounds().Height() + 1;
        // The window first, then the view that follows its size: added
        // before, the view would keep the menu bar's height as extra rows.
        ResizeTo(639, bar_height + 479);
        view = new GuestView(BRect(0, bar_height, 639, bar_height + 479));
        AddChild(view);
        CenterOnScreen();
        view->MakeFocus();
    }
    void MessageReceived(BMessage *message) override
    {
        switch (message->what)
        {
        case MenuChoice:
        {
            const auto action = HostMenu::Action(message->GetInt32("action", 0));
            if (action == HostMenu::Action::Open || action == HostMenu::Action::InsertCdrom ||
                action == HostMenu::Action::ChooseDriveD)
            {
                OpenPanel(action);
                break;
            }
            HostMenu::Post({action});
            break;
        }
        case PanelChoice:
        {
            entry_ref ref;
            if (message->FindRef("refs", &ref) != B_OK) break;
            BPath path(&ref);
            HostMenu::Post({HostMenu::Action(message->GetInt32("action", 0)), 0, path.Path()});
            break;
        }
        case FrameReady: ShowFrame(); break;
        case PauseShown: pause_item->SetMarked(message->GetBool("paused")); break;
        case StartFailed: Failed(message->GetString("text", "")); break;
        case ChooseMachine:
        {
            if (message->GetInt32("which", 1) == 0)
            {
                BMessage chosen(MachineFolder);
                choosing_machine = true;
                panel.reset(new BFilePanel(B_OPEN_PANEL, new BMessenger(this), nullptr, B_DIRECTORY_NODE, false, &chosen));
                panel->Window()->SetTitle("Choose the Windows 98 folder");
                panel->Show();
            }
            else be_app->PostMessage(B_QUIT_REQUESTED);
            break;
        }
        case MachineFolder:
        {
            entry_ref ref;
            if (message->FindRef("refs", &ref) != B_OK) break;
            BPath path(&ref);
            choosing_machine = false;
            std::ofstream(SettingsFolder() + "/machine-path") << path.Path() << "\n";
            arguments.restart = true;
            for (int i = 0; i < arguments.argc; ++i) arguments.restart_arguments.emplace_back(arguments.argv[i]);
            be_app->PostMessage(B_QUIT_REQUESTED);
            break;
        }
        case B_CANCEL:
            // The folder panel closed without a folder: the alert again.
            if (choosing_machine) { choosing_machine = false; Failed(failed_text); }
            break;
        case MachineEnded: be_app->PostMessage(B_QUIT_REQUESTED); break;
        default: BWindow::MessageReceived(message);
        }
    }
    // Keys go to Windows whatever Command does in the system, except Quit.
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
            if (const unsigned usage = HostInputRenku::Usage(key))
                Queue({Input::Key, int(usage), down, (modifiers() & B_NUM_LOCK) != 0});
            return;
        }
        case B_MODIFIERS_CHANGED:
            if (message->FindData("states", B_UINT8_TYPE, (const void **)&states, &size) == B_OK && size >= 16)
            {
                for (const uint8 key : HostInputRenku::Modifiers)
                    if (HostInputRenku::Down(states, key) != HostInputRenku::Down(last_states, key))
                        Queue({Input::Key, int(HostInputRenku::Usage(key)), HostInputRenku::Down(states, key),
                               (message->GetInt32("modifiers", 0) & B_NUM_LOCK) != 0});
                memcpy(last_states, states, 16);
                Queue({Input::Modifiers, int(HostInputRenku::UsbModifiers(states))});
            }
            return;
        }
        BWindow::DispatchMessage(message, target);
    }
    void WindowActivated(bool active) override
    {
        // Keys held when the window lost the keyboard go up for Windows.
        if (!active) { Queue({Input::Release}); memset(last_states, 0, sizeof last_states); }
    }
    bool QuitRequested() override
    {
        be_app->PostMessage(B_QUIT_REQUESTED);
        return false;
    }

  private:
    Arguments &arguments;
    GuestView *view = nullptr;
    BMenuItem *pause_item = nullptr;
    float bar_height = 0;
    uint8 last_states[16] = {};
    std::unique_ptr<BFilePanel> panel;
    std::string failed_text;
    bool choosing_machine = false; // the panel open is that of the Windows 98 folder

    BMenuItem *Item(const char *label, HostMenu::Action action)
    {
        auto *message = new BMessage(MenuChoice);
        message->AddInt32("action", int32(action));
        return new BMenuItem(label, message);
    }
    void OpenPanel(HostMenu::Action action)
    {
        BMessage chosen(PanelChoice);
        choosing_machine = false;
        chosen.AddInt32("action", int32(action));
        const uint32 nodes = action == HostMenu::Action::Open ? B_FILE_NODE
                           : action == HostMenu::Action::ChooseDriveD ? B_DIRECTORY_NODE : B_FILE_NODE | B_DIRECTORY_NODE;
        panel.reset(new BFilePanel(B_OPEN_PANEL, new BMessenger(this), nullptr, nodes, false, &chosen));
        panel->Window()->SetTitle(action == HostMenu::Action::Open ? "Open program"
                                  : action == HostMenu::Action::ChooseDriveD ? "Choose drive D:" : "Mount as CD-ROM");
        panel->Show();
    }
    void ShowFrame()
    {
        shared.frame_pending = false;
        int width, height;
        {
            std::lock_guard<std::mutex> hold(shared.lock);
            width = shared.width;
            height = shared.height;
            if (!view->bitmap || int(view->bitmap->Bounds().Width()) + 1 != width ||
                int(view->bitmap->Bounds().Height()) + 1 != height)
                view->bitmap.reset(new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGB32));
            auto *bits = static_cast<uint8 *>(view->bitmap->Bits());
            for (int row = 0; row < height; ++row)
                memcpy(bits + size_t(row) * view->bitmap->BytesPerRow(), &shared.frame[size_t(row) * width], size_t(width) * 4);
        }
        // The window follows the guest's screen, one canvas pixel per point.
        if (int(view->Bounds().Width()) + 1 != width || int(view->Bounds().Height()) + 1 != height)
            ResizeTo(width - 1, bar_height + height - 1);
        view->Invalidate();
    }
    void Failed(const std::string &text)
    {
        failed_text = text;
        // The last line the session wrote is its reason, in everyday words.
        std::string reason = text;
        while (!reason.empty() && reason.back() == '\n') reason.pop_back();
        if (const auto line = reason.rfind('\n'); line != std::string::npos) reason = reason.substr(line + 1);
        if (!reason.compare(0, 7, "Neo98: ")) reason = reason.substr(7);
        // shortcut: no setup assistant on Renku yet; the alert offers the folder instead.
        if (const auto setup = reason.find(" Run the setup assistant."); setup != std::string::npos) reason.erase(setup);
        std::string message = "Windows 98 could not start.\n\n" + reason + "\n\n";
        message += MachinePath().empty() && !getenv("NEO98_WIN98_ROOT")
                       ? "Choose the folder of an installed Windows 98: the one that holds the folder WINDOWS."
                       : "Choose another folder of an installed Windows 98, or quit.";
        auto *alert = new BAlert("Neo98", message.c_str(), "Choose folder" B_UTF8_ELLIPSIS, "Quit", nullptr,
                                 B_WIDTH_AS_USUAL, B_STOP_ALERT);
        alert->SetShortcut(1, B_ESCAPE);
        // It stays above the window without blocking it: Help and the file
        // panels still work.
        alert->SetFeel(B_FLOATING_SUBSET_WINDOW_FEEL);
        alert->AddToSubset(this);
        alert->Go(new BInvoker(new BMessage(ChooseMachine), this));
    }
};

class Neo98App final : public BApplication
{
  public:
    explicit Neo98App(Arguments &arguments) : BApplication(AppSignature), arguments(arguments) {}
    void ReadyToRun() override
    {
        window = new MainWindow(arguments);
        arguments.window = BMessenger(window);
        window->Show();
        machine = spawn_thread(RunMachine, "neo98 machine", B_NORMAL_PRIORITY, &arguments);
        resume_thread(machine);
    }
    void AboutRequested() override
    {
        auto *about = new BAboutWindow("Neo98", AppSignature);
        // As the Linux host's (tools/host_gtk_linux.h), with the licences.
        about->AddDescription("Windows 98 programs on your Renku OS desktop.");
        about->AddText("Neo98 is free software under the GNU General Public License, version 2 or later. "
                       "Its x86 engine, Unicorn, is under version 2 only.");
        about->Show();
    }
    bool QuitRequested() override
    {
        // The machine ends first; its end quits the application again.
        if (shared.machine_running)
        {
            HostMenu::Post({HostMenu::Action::Quit});
            return false;
        }
        if (machine >= 0) { status_t result; wait_for_thread(machine, &result); }
        return true;
    }

  private:
    Arguments &arguments;
    MainWindow *window = nullptr;
    thread_id machine = -1;
};
}

#if defined(NEO98_NO_UNICORN)
extern "C" bool neo98_direct_reserve(); // tools/host_direct_cpu_renku.inc
#endif

int main(int argc, char **argv)
{
    LinuxHost::Options options;
    if (!LinuxHost::Parse(argc, argv, options)) { LinuxHost::Help(true); return 2; }
    if (options.help) { LinuxHost::Help(true); return 0; }
    // Drive C: from the settings when neither the command line nor the
    // environment names one.
    bool named = getenv("NEO98_WIN98_ROOT") != nullptr;
    for (int i = 1; i < argc; ++i) named |= !strcmp(argv[i], "--drive-c") || !strcmp(argv[i], "--system-tree");
    if (const std::string path = MachinePath(); !named && !path.empty()) setenv("NEO98_WIN98_ROOT", path.c_str(), 1);
    Arguments arguments{argc, argv, options};
#if defined(NEO98_NO_UNICORN)
    // The direct engine's 4 GiB of guest addresses, before the Interface Kit
    // puts its shared memory there.
    if (!neo98_direct_reserve()) fprintf(stderr, "The guest's address range could not be reserved.\n");
#endif
    {
        Neo98App app(arguments);
        app.Run();
    }
    if (!arguments.restart) return 0;
    // A restart is a new team: the registrar knows this one as the running application.
    std::vector<const char *> again;
    const std::string executable = Executable();
    again.push_back(executable.c_str());
    for (size_t i = 1; i < arguments.restart_arguments.size(); ++i) again.push_back(arguments.restart_arguments[i].c_str());
    again.push_back(nullptr);
    extern char **environ;
    const thread_id team = load_image(int32(again.size() - 1), again.data(), const_cast<const char **>(environ));
    if (team < 0) { fprintf(stderr, "Restart failed: %s\n", strerror(team)); return 1; }
    resume_thread(team);
    return 0;
}
