// SPDX-License-Identifier: GPL-2.0-or-later
// The graphical host of Renku OS (a Haiku fork): a BApplication with one
// window, a menu bar and a view that shows the guest's screen, in the place of
// the SDL window and GTK shell of tools/neo98_linux.cpp. The machine runs on
// a thread of its own, as on Linux in its main loop: it alone touches the
// runtime. The window's thread queues keys, the mouse and menu requests for it
// (tools/host_menu_renku.h) and draws the frames it hands over.
//
// shortcut: left out for now, as the first native host:
// Vulkan/3D, game machine saved states, updates, cameras and the microphone.
#define private public
#include "../src/x86_app.h"
#undef private
#include "../src/usb_keys.h"
#include "guest_screen_scale.h"
#include "host_audio_renku.h"
#include "host_input_renku.h"
#include "host_clipboard_renku.h"
#include "host_dialogs_renku.h"
#include "host_menu_renku.h"
#include "host_settings_renku.h"
#include "host_setup_renku.h"
#include "host_seamless_renku.h"
#include "host_vulkan_renku.h"
#include "linux_session.h"
#include "host_cd_image.h"
#include "host_game_machine_renku.h"
#include "host_script_renku.h"
#include "host_dos_mode_renku.h"
#if defined(NEO98_VOS)
#include "host_file_types_vos.h"
#endif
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
#include <Region.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>
#include <image.h>
#include <algorithm>
#include <atomic>
#include <cmath>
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
    MenuState = 'nmst',    // what the menu shows (SendState)
    MachineEnded = 'nend',
    BringToFront = 'nfrt',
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
    std::atomic<bool> focused{true};           // the window has the keyboard
    // Vulkan (tools/host_vulkan_renku.h): the GuestView shows the GPU's
    // picture, which frame then has no pixels; and the view's size.
    std::atomic<bool> gpu_shown{false};
    std::atomic<int> view_width{640}, view_height{480};
} shared;
HostClipboardRenku::Clipboard clipboard;
// Files dropped on the window or opened with Neo98 in Tracker: each is opened
// in Windows, as SDL_DROPFILE is on Linux (docs/DRAG-AND-DROP.md).
void OpenRefs(const BMessage *message)
{
    entry_ref ref;
    for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; ++i)
        if (BPath path(&ref); path.InitCheck() == B_OK) HostMenu::Post({HostMenu::Action::Open, 0, path.Path()});
}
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
#if defined(NEO98_VOS)
    return HostSettings::Executable(); // /proc/self/exe, as on Linux
#endif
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
    BView *view = nullptr;  // the GuestView, for Vulkan's surface
    bool restart = false;
    std::vector<std::string> restart_arguments;
};

// What the menu bar and the settings show, from the machine's thread to the
// window's: HostMenu::State, as far as this host has it.
void SendState(const BMessenger &window, const HostMenu::State &menu)
{
    BMessage state(MenuState);
    state.AddBool("paused", menu.paused);
    state.AddBool("pause_unfocused", menu.pause_unfocused);
    state.AddBool("wheel_focus", menu.wheel_focus);
    state.AddBool("online", menu.online);
    state.AddBool("listen_any", menu.net_listen.compare(0, 4, "127.") != 0);
    state.AddBool("fullscreen", menu.fullscreen);
    state.AddBool("seamless", menu.seamless);
    state.AddInt32("scale", menu.scale);
    state.AddString("cdrom", menu.cdrom.c_str());
    state.AddString("drive_d", menu.drive_d.c_str());
    for (const auto &port : menu.com) state.AddString("com", port.c_str());
    window.SendMessage(&state);
}

// The machine: the session of tools/linux_session.h and the loop of
// tools/neo98_linux.cpp, without what this host leaves out.
int32 RunMachine(void *data)
{
    auto &arguments = *static_cast<Arguments *>(data);
    const auto &options = arguments.options;
    static HostAudio::Device audio;
    audio.Install();
    RenkuVulkan::Presenter vulkan;
    vulkan.Install(arguments.view);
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
    std::chrono::steady_clock::time_point seamless_empty{}; // since when the view has shown no window
    // Seamless from the start: Windows boots and its first program opens
    // with no window to show for a while; waited for longer, until then.
    bool seamless_starting = options.seamless;
    std::map<unsigned, UsbKeys::Key> held; // by USB usage
    unsigned buttons = 0;
    bool running = true, reboot = false, exitwindows = false, paused = false, auto_paused = false, quit = false;
    unsigned session_code = 0; // the code of Windows' end: MS-DOS mode (tools/host_dos_mode_renku.h)
    // The menu's state, as tools/neo98_linux.cpp keeps it.
    HostMenu::State menu;
    menu.scale = int(options.scale == 2 ? 2 : 1);
    menu.fullscreen = options.fullscreen;
    menu.seamless = options.seamless;
    menu.online = !options.offline;
    menu.net_listen = session.network.ListenPolicy();
    menu.pause_unfocused = options.pause_unfocused;
    menu.wheel_focus = options.wheel_focus;
    User::SetWheelToPointer(!menu.wheel_focus);
    for (unsigned port = 0; port < 4; ++port)
        if (const char *value = getenv(("NEO98_COM" + std::to_string(port + 1)).c_str())) menu.com[port] = value;
    for (int i = 1; i + 1 < arguments.argc; ++i)
    {
        const std::string value = arguments.argv[i + 1];
        if (value.size() < 3 || value[1] != '=') continue;
        if (!strcmp(arguments.argv[i], "--cdrom")) menu.cdrom = value.substr(2);
        else if (!strcmp(arguments.argv[i], "--drive") && HostVolume::Fold(value[0]) == 'D') menu.drive_d = value.substr(2);
    }
    SendState(arguments.window, menu);
    unsigned long long last_hash = 0, last_serial = ~0ull;
    const void *last_console = nullptr;
    int last_width = 0, last_height = 0;
    auto last_present = std::chrono::steady_clock::now();
    // NEO98_FRAME_STATS: pictures shown per second, and how many of them Vulkan presented.
    const bool frame_stats = getenv("NEO98_FRAME_STATS") != nullptr;
    unsigned shown_frames = 0, gpu_frames = 0;
    auto stats_start = last_present;
    const auto pause = [&](bool value, const char *why = "the host") {
        if (paused == value) return;
        paused = value;
        X86::Application::PauseMachine(value);
        printf("NEO98 HOST pause %s (%s)\n", value ? "on" : "off", why);
        fflush(stdout);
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
    // The clipboard both ways, with the paths of tools/neo98_linux.cpp.
    clipboard.to_guest = map_host_file;
    clipboard.to_host = [&](const std::string &guest, std::string &host) {
        if (guest.size() < 3 || guest[1] != ':') return false;
        const char letter = char(HostVolume::Fold(guest[0]));
        const auto root = roots.find(letter);
        if (root == roots.end()) return false;
        host = root->second;
        std::string prefix = guest.substr(0, 2);
        for (size_t at = 3; at < guest.size();)
        {
            size_t end = guest.find('\\', at);
            if (end == std::string::npos) end = guest.size();
            std::string part = guest.substr(at, end - at);
            at = end + 1;
            if (part.empty()) continue;
            prefix += "\\" + part;
            Volume::Entry entry;
            if (Volume::Mounted(letter) && Volume::Mounted(letter)->Find(prefix.c_str(), entry)) part = entry.name;
            if (part == ".." || part == ".") return false;
            host += "/" + HostVolume::ToHost(part);
        }
        if (auto *drive = dynamic_cast<HostVolume::Drive *>(Volume::Mounted(letter)))
            if (const std::string known = drive->HostFile(guest.c_str()); !known.empty()) host = known;
        char real[PATH_MAX], base[PATH_MAX];
        if (!realpath(host.c_str(), real) || !realpath(root->second.c_str(), base)) return false;
        const auto relative = std::filesystem::path(real).lexically_relative(base);
        if (relative.empty() || *relative.begin() == "..") return false;
        host = real;
        return true;
    };
    clipboard.Install();
    auto next_handoff = std::chrono::steady_clock::now();
    RenkuScript::Script script; // NEO98_HOST_INPUT and NEO98_HOST_DEADLINE of the host tests
    RenkuDosMode::Failures dos_failures; // the alert of a DOS program that failed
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
        bool menu_changed = false;
        const char *pause_why = nullptr;
        const auto roots_before = roots; // a drive the menu changed goes to the DOS machine, as on Linux
        while (HostMenu::Next(request))
        {
            using Action = HostMenu::Action;
            menu_changed = true;
            if (request.action == Action::Quit) running = !(quit = true);
            else if (request.action == Action::Reboot) { reboot = true; running = false; }
            else if (request.action == Action::Pause) { menu.paused = !menu.paused; pause_why = "menu"; }
            else if (request.action == Action::PauseUnfocused) menu.pause_unfocused = !menu.pause_unfocused;
            else if (request.action == Action::WheelFocus)
            {
                menu.wheel_focus = !menu.wheel_focus;
                User::SetWheelToPointer(!menu.wheel_focus);
            }
            else if (request.action == Action::Fullscreen) menu.fullscreen = !menu.fullscreen;
            else if (request.action == Action::Seamless)
            {
                // As set_seamless in tools/neo98_linux.cpp: the guest's
                // screen becomes the Renku screen, or the registry's size
                // again, with the screen's size a mode.
                menu.seamless = !menu.seamless;
                seamless_starting = false;
                if (menu.seamless) menu.fullscreen = false;
                const BRect screen = BScreen().Frame();
                X86::Application::SetHostDisplay(menu.seamless ? int(screen.Width()) + 1 : 0,
                                                 menu.seamless ? int(screen.Height()) + 1 : 0, true);
                if (!menu.seamless) X86::Application::OfferHostScreen(int(screen.Width()) + 1, int(screen.Height()) + 1);
                X86::Application::SetHostWorkArea(menu.seamless && !options.seamless_taskbar);
                fprintf(stderr, "NEO98 seamless=%d\n", menu.seamless);
                // shortcut: the new size waits for a GetMessage of the guest,
                // which an idle desktop makes once a minute; a pointer move
                // there and back wakes the window under the pointer.
                const int x = session.app->mouse_x, y = session.app->mouse_y;
                session.app->MouseButtons(x > 0 ? x - 1 : x + 1, y, buttons);
                session.app->MouseButtons(x, y, buttons);
            }
            else if (request.action == Action::Scale) menu.scale = request.value == 2 ? 2 : 1;
            else if (request.action == Action::Network)
            {
                menu.online = request.value;
                session.network.SetOnline(menu.online);
            }
            else if (request.action == Action::NetworkListen)
            {
                session.network.SetListen(request.value ? "any" : "127.0.0.1");
                menu.net_listen = session.network.ListenPolicy();
            }
            else if (request.action == Action::ComPort)
            {
                // As on Linux: the serial provider opens the endpoint the
                // next time Windows opens the port.
                const std::string name = "NEO98_COM" + std::to_string(request.value);
                if (request.path.empty()) unsetenv(name.c_str());
                else setenv(name.c_str(), request.path.c_str(), 1);
                menu.com[request.value - 1] = request.path;
            }
            else if (request.action == Action::Edit)
            {
                // Cut, Copy and Paste are Ctrl+X, C and V for the program in front.
                X86::Application::HostActivation(true);
                session.app->Key(unsigned(request.value), 0, false, true);
                session.app->KeyUp(unsigned(request.value));
                session.app->KeyboardModifiers(0);
            }
            else if (request.action == Action::StartMenu)
            {
                // A click on the Start button, where the taskbar is.
                X86::Application::HostActivation(true);
                Gdi::RECT bar = {};
                if (const unsigned tray = User::FindWindow("Shell_TrayWnd", nullptr); tray && User::GetWindowRect(tray, &bar))
                {
                    session.app->MouseButtons(std::max(0, bar.left) + 20, std::max(0, bar.top) + 14, 1);
                    session.app->MouseButtons(std::max(0, bar.left) + 20, std::max(0, bar.top) + 14, 0);
                }
            }
            else if (request.action == Action::CtrlAltDelete) X86::Application::RequestCtrlAltDelete();
            else if (request.action == Action::DosSettings) RenkuDosMode::Settings(*session.app, request.path, map_host_file);
            else if (request.action == Action::Report) session.Report("host-request");
            else if (request.action == Action::GameList)
            {
                std::vector<HostDialogsRenku::Game> games;
                for (const auto &game : HostGameMachine::List(roots['C']))
                    games.push_back({game.name, game.folder, game.running});
                (new HostDialogsRenku::GameListWindow(games))->Show();
            }
            else if (request.action == Action::GameLaunch)
            {
                const auto folder = HostGameMachine::Resolve(request.path, roots['C']);
                if (folder.empty() || !HostGameMachine::Spawn({Executable(), "--game-machine", folder}, {}))
                    HostMenu::Notice("Game machine", "Could not start the game machine.", B_WARNING_ALERT);
            }
            else if (request.action == Action::GameCreate)
            {
                // As on Linux: a clone of this machine with write layers
                // above its drives, which runs the one program.
                HostGameMachine::Request make;
                make.machine = roots['C'];
                make.program = GuestPath(request.path, roots);
                if (make.program.empty()) map_host_file(request.path, make.program);
                make.program_file = request.path;
                make.source.scale = menu.scale;
                make.source.seamless = menu.seamless;
                make.source.online = menu.online;
                make.source.net_listen = menu.net_listen;
                make.source.pause_unfocused = menu.pause_unfocused;
                for (const auto &root : roots)
                    if (root.first > 'C' && Volume::Type(root.first) != Volume::Cdrom)
                        make.source.drives[root.first - 'A'] = root.second;
                for (unsigned port = 0; port < 4; ++port) make.source.com[port] = menu.com[port];
                Registry::Flush();
                HostGameMachine::Result result;
                if (!HostGameMachine::Create(make, Executable(), result))
                    HostMenu::Notice("Game machine", result.error.c_str(), B_WARNING_ALERT);
                else if (!HostGameMachine::Spawn({Executable(), "--game-machine", result.folder}, {}))
                    HostMenu::Notice("Game machine", "The game machine was created but could not be started.", B_WARNING_ALERT);
                else
                    fprintf(stderr, "NEO98 game machine created name=%s folder=%s\n", result.name.c_str(), result.folder.c_str());
            }
            else if (request.action == Action::Open)
            {
                // A disc image is put into the CD-ROM drive, as on Linux.
                const auto dot = request.path.rfind('.');
                const std::string extension = dot == std::string::npos ? "" : request.path.substr(dot);
                if (!strcasecmp(extension.c_str(), ".iso") || !strcasecmp(extension.c_str(), ".cue"))
                {
                    HostMenu::Post({Action::InsertCdrom, 0, request.path});
                    continue;
                }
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
                roots['D'] = menu.drive_d = added_drive_d = request.path;
                if (cdrom_letter == 'D')
                {
                    cdrom_letter = 0;
                    menu.cdrom.clear();
                    changed_cdroms['D'].clear();
                }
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
                menu.cdrom = changed_cdroms[letter] = request.path;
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
                menu.cdrom.clear();
                cdrom_letter = 0;
            }
        }
#ifdef NEO98_WITH_DOSBOX
        if (roots != roots_before) session.RefreshDos(&roots);
#endif
        // Machine > Pause, and Pause when focus is lost, as on Linux.
        auto_paused = menu.pause_unfocused && !shared.focused;
        if (paused != (menu.paused || auto_paused))
        {
            pause(menu.paused || auto_paused, pause_why ? pause_why : auto_paused ? "NEO98 lost the focus" : "NEO98 has the focus again");
            menu_changed = true;
        }
        if (menu_changed) SendState(arguments.window, menu);
        clipboard.Pump();
        // What a second start on the same drive C: handed over
        // (tools/host_single.h), as on Linux.
        if (const auto now = std::chrono::steady_clock::now(); now >= next_handoff)
        {
            std::vector<std::string> handed;
            HostSingle::Take(handed);
            for (const auto &line : handed)
            {
                BMessage front(BringToFront);
                arguments.window.SendMessage(&front);
                if (!line.compare(0, 5, "open ")) HostMenu::Post({HostMenu::Action::Open, 0, line.substr(5)});
            }
            next_handoff = now + std::chrono::milliseconds(200);
        }
        // Windows draws its pointer into its screen while the host's is hidden
        // over it (GuestView), as on Linux; off by default in User.
        User::ShowPointer(shared.pointer_in_guest && !last_console && !seamless.Shown());
        if (!script.Pump(session)) { running = false; quit = script.expired; }
        dos_failures.Pump(session);
        if (!paused) session.app->Pump(8);
        // Windows ended: by ExitWindowsEx (the hook) or with its shell, as on Linux.
        unsigned end_flags = 0, end_code = 0;
        if (session_end.requested || (session.app->Status() == X86::Application::Exited &&
                                      X86::Application::SessionCommitted(end_flags, end_code)))
        {
            const unsigned flags = session_end.requested ? session_end.flags : end_flags;
            reboot = exitwindows = !(flags & 9) || (flags & 2);
            session_code = session_end.requested ? session_end.code : end_code;
            running = false;
        }
        vulkan.Enable(!menu.seamless);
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
        if (menu.seamless && pixels && !last_console && RenkuSeamless::Seamless::Fits(width, height))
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
        // With no Windows window left there is nothing to give Shift+Alt+S to,
        // and nothing on the screen: back to the main window, which also saves
        // seamless off. The wait lets one window close as the next opens.
        if (seamless.Shown() && !seamless.Empty()) seamless_starting = false;
        if (!seamless.Shown() || !seamless.Empty()) seamless_empty = {};
        else if (seamless_empty == std::chrono::steady_clock::time_point{}) seamless_empty = now;
        else if (now - seamless_empty >= std::chrono::seconds(seamless_starting ? 30 : 2))
        {
            HostMenu::Post({HostMenu::Action::Seamless});
            seamless_empty = {};
        }
        if (dirty && pixels && width > 0 && height > 0 && now - last_present >= std::chrono::milliseconds(16))
        {
            shared.gpu_shown = false;
            {
                std::lock_guard<std::mutex> hold(shared.lock);
                shared.frame.assign(pixels, pixels + size_t(width) * height);
                shared.width = width;
                shared.height = height;
            }
            if (!shared.frame_pending.exchange(true)) arguments.window.SendMessage(FrameReady);
            last_present = now;
            ++shown_frames;
        }
        else if (dirty && !pixels && vulkan.Attached() && width > 0 && height > 0 &&
                 now - last_present >= std::chrono::milliseconds(16))
        {
            if (vulkan.Present(shared.view_width, shared.view_height, width, height))
            {
                ++shown_frames, ++gpu_frames;
                // The window learns the screen's size, for its own size and the pointer.
                if (!shared.gpu_shown.exchange(true) || shared.width != width || shared.height != height)
                {
                    {
                        std::lock_guard<std::mutex> hold(shared.lock);
                        shared.frame.clear();
                        shared.width = width;
                        shared.height = height;
                    }
                    if (!shared.frame_pending.exchange(true)) arguments.window.SendMessage(FrameReady);
                }
            }
            else last_serial = ~0ull;  // the CPU picture, next time round
            last_present = now;
        }
        if (frame_stats && now - stats_start >= std::chrono::seconds(5))
        {
            const double seconds = std::chrono::duration<double>(now - stats_start).count();
            fprintf(stderr, "NEO98 HOST frames %.1f/s (Vulkan %.1f/s) %dx%d\n", shown_frames / seconds, gpu_frames / seconds, width, height);
            shown_frames = gpu_frames = 0;
            stats_start = now;
        }
        if (paused || !session.app->SystemRunnable()) snooze(1000);
    }
    pause(false);
    release();
    clipboard.Remove();
    RenkuSettings::Save(menu);
    seamless.Close();
    shared.machine_running = false;
    if (session.app->Status() == X86::Application::Failed) fprintf(stderr, "%s\n", session.app->Error());
    reboot |= RenkuDosMode::End(session, exitwindows, session_code, quit);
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
        // What the menu changed, as on Linux.
        again.insert(again.end(), {menu.fullscreen ? "--fullscreen" : "--no-fullscreen", menu.online ? "--online" : "--offline",
                                   "--net-listen", menu.net_listen, menu.pause_unfocused ? "--pause-unfocused" : "--no-pause-unfocused",
                                   menu.wheel_focus ? "--wheel-focus" : "--wheel-pointer", "--scale", std::to_string(menu.scale),
                                   menu.seamless ? "--seamless" : "--no-seamless"});
        arguments.restart = true;
    }
    session.Stop();
    audio.Stop();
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
    int canvas_width = 0, canvas_height = 0;  // the guest's screen
    void Draw(BRect) override
    {
        // Vulkan's picture is the view's view bitmap (tools/host_vulkan_renku.h).
        if (shared.gpu_shown) return;
        if (!bitmap) { FillRect(Bounds()); return; }
        // Black bars beside or above the picture where the screen has
        // another shape than the guest's, as the Linux host letterboxes.
        const BRect picture = Picture();
        BRegion bars(Bounds());
        bars.Exclude(picture);
        FillRegion(&bars);
        DrawBitmap(bitmap.get(), bitmap->Bounds(), picture, B_FILTER_BITMAP_BILINEAR);
    }
    // Where the guest's screen is shown: all of the view, or in full screen
    // the largest rectangle of the guest's shape in the middle of it.
    BRect Picture() const
    {
        const BRect view = Bounds();
        if (!canvas_width) return view;
        const float cw = canvas_width, ch = canvas_height;
        const float vw = view.Width() + 1, vh = view.Height() + 1;
        const float factor = std::min(vw / cw, vh / ch);
        const float w = std::round(cw * factor), h = std::round(ch * factor);
        const float left = std::floor((vw - w) / 2), top = std::floor((vh - h) / 2);
        return BRect(left, top, left + w - 1, top + h - 1);
    }
    // The guest draws its own pointer into its screen; the host's would cover it.
    void MouseMoved(BPoint where, uint32 transit, const BMessage *) override
    {
        static const BCursor none(B_CURSOR_ID_NO_CURSOR);
        // Once there is a screen: the view keeps the cursor it is given,
        // and the pointer may well be inside already when the first frame comes.
        if (canvas_width && !cursor_hidden) { SetViewCursor(&none); cursor_hidden = true; }
        if (transit == B_ENTERED_VIEW || transit == B_INSIDE_VIEW) shared.pointer_in_guest = true;
        else if (transit == B_EXITED_VIEW || transit == B_OUTSIDE_VIEW) shared.pointer_in_guest = false;
        Pointer(where);
    }
    void FrameResized(float width, float height) override
    {
        shared.view_width = int(width) + 1;
        shared.view_height = int(height) + 1;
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
        if (!canvas_width) return;
        uint32 held = 0;
        if (const BMessage *message = Window()->CurrentMessage()) held = uint32(message->GetInt32("buttons", 0));
        const BRect canvas(0, 0, canvas_width - 1, canvas_height - 1), view = Picture();
        const int x = std::clamp(int((where.x - view.left) * (canvas.Width() + 1) / (view.Width() + 1)), 0, int(canvas.Width()));
        const int y = std::clamp(int((where.y - view.top) * (canvas.Height() + 1) / (view.Height() + 1)), 0, int(canvas.Height()));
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
        // Command (Alt) belongs to Windows here: of the system's shortcuts only
        // Quit stays, and the menu's own few (DispatchMessage).
        for (const char key : {'W', 'X', 'C', 'V', 'A'}) RemoveShortcut(key, B_COMMAND_KEY);
        using Action = HostMenu::Action;
        bar = new BMenuBar(BRect(0, 0, 0, 0), "menu bar");
        auto *file = new BMenu("File");
        file->AddItem(Item("Open program" B_UTF8_ELLIPSIS, Action::Open));
        file->AddItem(Item("Open as game machine" B_UTF8_ELLIPSIS, Action::GameCreate));
        file->AddItem(Item("Game machines" B_UTF8_ELLIPSIS, Action::GameList));
        file->AddSeparatorItem();
        file->AddItem(Item("Settings" B_UTF8_ELLIPSIS, Action::Preferences));
        file->ItemAt(file->CountItems() - 1)->SetShortcut(',', B_COMMAND_KEY);
        file->AddSeparatorItem();
        file->AddItem(new BMenuItem("Quit", new BMessage(B_QUIT_REQUESTED), 'Q'));
        bar->AddItem(file);
        // Cut, Copy and Paste of the program in front, as on Linux; their keys
        // are Windows' own Ctrl+X, C and V.
        auto *edit = new BMenu("Edit");
        edit->AddItem(Item("Cut", Action::Edit, 'X'));
        edit->AddItem(Item("Copy", Action::Edit, 'C'));
        edit->AddItem(Item("Paste", Action::Edit, 'V'));
        bar->AddItem(edit);
        auto *machine = new BMenu("Machine");
        machine->AddItem(pause_item = Item("Pause", Action::Pause));
        pause_item->SetShortcut('P', B_COMMAND_KEY | B_SHIFT_KEY);
        machine->AddItem(pause_unfocused_item = Item("Pause when focus is lost", Action::PauseUnfocused));
        machine->AddSeparatorItem();
        machine->AddItem(Item("Restart", Action::Reboot));
        machine->AddItem(Item("Send Ctrl+Alt+Delete", Action::CtrlAltDelete));
        machine->AddItem(wheel_focus_item = Item("Mouse wheel follows focus", Action::WheelFocus));
        machine->AddSeparatorItem();
        machine->AddItem(Item("Write crash report", Action::Report));
        bar->AddItem(machine);
        auto *view_menu = new BMenu("View");
        view_menu->AddItem(fullscreen_item = Item("Full screen", Action::Fullscreen));
        fullscreen_item->SetShortcut('F', B_COMMAND_KEY | B_SHIFT_KEY);
        view_menu->AddItem(seamless_item = Item("Seamless", Action::Seamless));
        seamless_item->SetShortcut('S', B_COMMAND_KEY | B_SHIFT_KEY);
        view_menu->AddSeparatorItem();
        view_menu->AddItem(scale_items[0] = Item("Scale 1×", Action::Scale, 1));
        view_menu->AddItem(scale_items[1] = Item("Scale 2×", Action::Scale, 2));
        bar->AddItem(view_menu);
        auto *drives = new BMenu("Drives");
        drives->AddItem(Item("Folder as drive D:" B_UTF8_ELLIPSIS, Action::ChooseDriveD));
        drives->AddItem(Item("CD-ROM image" B_UTF8_ELLIPSIS, Action::InsertCdrom));
        drives->AddItem(Item("Folder as CD-ROM" B_UTF8_ELLIPSIS, Action::InsertCdrom, 1));
        drives->AddItem(eject_item = Item("Eject CD-ROM", Action::EjectCdrom));
        eject_item->SetEnabled(false);
        drives->AddSeparatorItem();
        auto *serial = new BMenu("Serial ports");
        for (int port = 1; port <= 4; ++port)
            serial->AddItem(Item(("COM" + std::to_string(port) + B_UTF8_ELLIPSIS).c_str(), Action::ComPort, port));
        drives->AddItem(serial);
        bar->AddItem(drives);
        auto *network = new BMenu("Network");
        network->AddItem(online_item = Item("Connected", Action::Network));
        network->AddItem(listen_item = Item("Allow LAN connections", Action::NetworkListen));
        bar->AddItem(network);
        auto *window = new BMenu("Window");
        window->AddItem(Item("Minimize", Action::Minimize));
        window->AddItem(Item("Start menu", Action::StartMenu));
        bar->AddItem(window);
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
        arguments.view = view;
        // Where it was last, if that is still on the screen.
        BPoint last;
        if (sscanf(RenkuSettings::window.c_str(), "%f,%f", &last.x, &last.y) == 2 && BScreen(this).Frame().Contains(last))
            MoveTo(last);
        else CenterOnScreen();
        view->MakeFocus();
        be_clipboard->StartWatching(BMessenger(this));
    }
    void MessageReceived(BMessage *message) override
    {
        switch (message->what)
        {
        case MenuChoice:
        {
            using Action = HostMenu::Action;
            const auto action = Action(message->GetInt32("action", 0));
            int value = message->GetInt32("value", 0);
            if (action == Action::Open || action == Action::GameCreate || action == Action::InsertCdrom ||
                action == Action::ChooseDriveD)
            {
                OpenPanel(action, value);
                break;
            }
            if (action == Action::ComPort)
            {
                (new HostDialogsRenku::ComWindow(this, unsigned(value), com[value - 1].c_str()))->Show();
                break;
            }
            if (action == Action::Minimize) { Minimize(true); break; }
            if (action == Action::Preferences)
            {
                if (!settings.IsValid())
                {
                    BMessage choose(MenuChoice);
                    choose.AddInt32("action", int32(Action::ChooseDriveD));
                    auto *window = new HostDialogsRenku::SettingsWindow(this, choose);
                    settings = BMessenger(window);
                    if (last_state.what) window->ShowState(&last_state);
                    window->Show();
                }
                else if (BLooper *looper; settings.Target(&looper)) static_cast<BWindow *>(looper)->Activate();
                break;
            }
            // The items that turn something on or off say which.
            if (action == Action::Network) value = !online_item->IsMarked();
            else if (action == Action::NetworkListen) value = !listen_item->IsMarked();
            HostMenu::Post({action, value});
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
        case MenuState: ShowState(message); break;
        case B_CLIPBOARD_CHANGED: clipboard.Changed(); break;
        case B_SIMPLE_DATA:
            if (message->WasDropped() && message->HasRef("refs")) { OpenRefs(message); Activate(); break; }
            BWindow::MessageReceived(message);
            break;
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
        case BringToFront: Activate(); break;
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
            // Command with a key of the menu (Quit, Pause, Fullscreen) is the menu's.
            const uint32 held = uint32(message->GetInt32("modifiers", 0));
            if (down && (held & B_COMMAND_KEY) && HasShortcut(uint32(message->GetInt32("raw_char", 0)), held)) break;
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
        shared.focused = active;
    }
    bool QuitRequested() override
    {
        be_app->PostMessage(B_QUIT_REQUESTED);
        return false;
    }

  private:
    Arguments &arguments;
    GuestView *view = nullptr;
    BMenuBar *bar = nullptr;
    BMenuItem *pause_item = nullptr, *pause_unfocused_item = nullptr, *wheel_focus_item = nullptr;
    BMenuItem *fullscreen_item = nullptr, *seamless_item = nullptr, *scale_items[2] = {}, *eject_item = nullptr;
    BMenuItem *online_item = nullptr, *listen_item = nullptr;
    std::string com[4];
    BMessenger settings;  // File > Settings… while it is open
    BMessage last_state;  // the machine's last SendState
    float bar_height = 0;
    int scale = 1;           // View > Scale
    bool fullscreen = false; // View > Fullscreen
    BRect windowed;          // the frame before full screen
    uint8 last_states[16] = {};
    std::unique_ptr<BFilePanel> panel;
    std::string failed_text;
    bool choosing_machine = false; // the panel open is that of the Windows 98 folder

    BMenuItem *Item(const char *label, HostMenu::Action action, int value = 0)
    {
        auto *message = new BMessage(MenuChoice);
        message->AddInt32("action", int32(action));
        message->AddInt32("value", value);
        return new BMenuItem(label, message);
    }
    // `folder`: Folder as CD-ROM rather than an image.
    void OpenPanel(HostMenu::Action action, bool folder)
    {
        using Action = HostMenu::Action;
        BMessage chosen(PanelChoice);
        choosing_machine = false;
        chosen.AddInt32("action", int32(action));
        const bool directory = action == Action::ChooseDriveD || (action == Action::InsertCdrom && folder);
        panel.reset(new BFilePanel(B_OPEN_PANEL, new BMessenger(this), nullptr, directory ? B_DIRECTORY_NODE : B_FILE_NODE,
                                   false, &chosen));
        panel->Window()->SetTitle(action == Action::Open ? "Open program" : action == Action::GameCreate ? "Open as game machine"
                                  : action == Action::ChooseDriveD ? "Folder as drive D:"
                                  : folder ? "Folder as CD-ROM" : "CD-ROM image");
        panel->Show();
    }
    // The state the machine sent (SendState): marks, and the window's size.
    void ShowState(const BMessage *state)
    {
        last_state = *state;
        if (BLooper *looper; settings.Target(&looper) && looper->Lock())
        {
            static_cast<HostDialogsRenku::SettingsWindow *>(looper)->ShowState(state);
            looper->Unlock();
        }
        pause_item->SetMarked(state->GetBool("paused"));
        pause_unfocused_item->SetMarked(state->GetBool("pause_unfocused"));
        wheel_focus_item->SetMarked(state->GetBool("wheel_focus"));
        online_item->SetMarked(state->GetBool("online"));
        listen_item->SetMarked(state->GetBool("listen_any"));
        eject_item->SetEnabled(*state->GetString("cdrom", ""));
        for (int32 i = 0; i < 4; ++i) com[i] = state->GetString("com", i, "");
        const int wanted = state->GetInt32("scale", 1);
        scale_items[0]->SetMarked(wanted == 1);
        scale_items[1]->SetMarked(wanted == 2);
        fullscreen_item->SetMarked(state->GetBool("fullscreen"));
        seamless_item->SetMarked(state->GetBool("seamless"));
        if (wanted != scale) { scale = wanted; FitToFrame(); }
        SetFullscreen(state->GetBool("fullscreen"));
    }
    // Full screen: no border, no menu bar (Command+Shift+F comes back), the
    // guest's screen as large as it fits, letterboxed (GuestView::Picture);
    // Windows is offered the host's screen size as a mode (OfferHostScreen),
    // which fills it.
    void FrameMoved(BPoint where) override
    {
        BWindow::FrameMoved(where);
        if (fullscreen) return;
        std::lock_guard<std::mutex> hold(RenkuSettings::window_lock);
        RenkuSettings::window = std::to_string(int(where.x)) + "," + std::to_string(int(where.y));
    }
    void SetFullscreen(bool on)
    {
        if (on == fullscreen) return;
        fullscreen = on;
        if (on)
        {
            windowed = Frame();
            bar->Hide();
            SetLook(B_NO_BORDER_WINDOW_LOOK);
            const BRect screen = BScreen(this).Frame();
            MoveTo(screen.LeftTop());
            ResizeTo(screen.Width(), screen.Height());
            view->MoveTo(0, 0);
            view->ResizeTo(screen.Width(), screen.Height());
        }
        else
        {
            bar->Show();
            SetLook(B_TITLED_WINDOW_LOOK);
            MoveTo(windowed.LeftTop());
            view->MoveTo(0, bar_height);
            FitToFrame();
        }
    }
    // The window follows the guest's screen, `scale` points per canvas pixel.
    void FitToFrame()
    {
        if (fullscreen || !view->canvas_width) return;
        const BRect canvas(0, 0, view->canvas_width - 1, view->canvas_height - 1);
        const float width = (canvas.Width() + 1) * scale, height = (canvas.Height() + 1) * scale;
        if (Bounds().Width() + 1 != width || Bounds().Height() + 1 != bar_height + height)
            ResizeTo(width - 1, bar_height + height - 1);
        view->ResizeTo(width - 1, height - 1);
    }
    void ShowFrame()
    {
        shared.frame_pending = false;
        bool picture = false;
        {
            std::lock_guard<std::mutex> hold(shared.lock);
            const int width = view->canvas_width = shared.width;
            const int height = view->canvas_height = shared.height;
            // An empty frame: Vulkan shows the picture, this learns its size.
            if ((picture = !shared.frame.empty()))
            {
                if (!view->bitmap || int(view->bitmap->Bounds().Width()) + 1 != width ||
                    int(view->bitmap->Bounds().Height()) + 1 != height)
                    view->bitmap.reset(new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGB32));
                auto *bits = static_cast<uint8 *>(view->bitmap->Bits());
                for (int row = 0; row < height; ++row)
                    memcpy(bits + size_t(row) * view->bitmap->BytesPerRow(), &shared.frame[size_t(row) * width], size_t(width) * 4);
            }
        }
        FitToFrame();
        if (picture) view->Invalidate();
    }
    void Failed(const std::string &text)
    {
        failed_text = text;
        // The last line the session wrote is its reason, in everyday words.
        std::string reason = text;
        while (!reason.empty() && reason.back() == '\n') reason.pop_back();
        if (const auto line = reason.rfind('\n'); line != std::string::npos) reason = reason.substr(line + 1);
        if (!reason.compare(0, 7, "Neo98: ")) reason = reason.substr(7);
        // A machine that fails to start: the alert offers another folder.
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
#if defined(NEO98_VOS)
        HostFileTypesVos::Install(AppSignature); // Renku's package does it (neo98-file-types)
#endif
        // No Windows 98 yet: the setup assistant, and a new start with what it chose.
        if (RenkuSetup::Needed(arguments.argc, arguments.argv))
        {
            (new RenkuSetup::Window([this](const std::string &folder) {
                if (!RenkuSetup::Remember(folder)) return;
                arguments.restart = true;
                for (int i = 0; i < arguments.argc; ++i)
                    if (strcmp(arguments.argv[i], "--setup-linux")) arguments.restart_arguments.emplace_back(arguments.argv[i]);
                PostMessage(B_QUIT_REQUESTED);
            }))->Show();
            return;
        }
        window = new MainWindow(arguments);
        arguments.window = BMessenger(window);
        window->Show();
        machine = spawn_thread(RunMachine, "neo98 machine", B_NORMAL_PRIORITY, &arguments);
        resume_thread(machine);
    }
    void RefsReceived(BMessage *message) override { OpenRefs(message); }
    void AboutRequested() override
    {
        auto *about = new BAboutWindow("Neo98", AppSignature);
#if defined(NEO98_VERSION)
        // The package's version, which may have a fourth number (this fork's
        // releases) that the resource's app_version can't hold.
        about->SetVersion(NEO98_VERSION);
#endif
        // As the Linux host's (tools/host_gtk_linux.h), with the licences.
        // Not AddCopyright, which adds "All Rights Reserved" to free software.
        about->AddText("Copyright © 2025–2026 Andreas Horvath and the Neo98 contributors.");
#if defined(NEO98_VOS)
        about->AddDescription("Windows 98 programs on your VitruvianOS desktop.");
#else
        about->AddDescription("Windows 98 programs on your Renku OS desktop.");
#endif
#if defined(NEO98_NO_UNICORN)
        // The direct engine runs the guest's code on the processor itself.
        about->AddText("Neo98 is free software under the GNU General Public License, version 2 or later.");
#elif defined(__aarch64__)
        // V\OS arm64: FEXCore translates the guest's code, Unicorn runs its 16-bit parts.
        about->AddText("Neo98 is free software under the GNU General Public License, version 2 or later. "
                       "Its x86 translator, FEX, is under the MIT License, and Unicorn, which runs 16-bit code, "
                       "under version 2 of the GPL only.");
#else
        about->AddText("Neo98 is free software under the GNU General Public License, version 2 or later. "
                       "Its x86 engine, Unicorn, is under version 2 only.");
#endif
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
extern "C" bool neo98_direct_reserve(); // tools/host_direct_cpu_renku.inc, tools/host_direct_cpu.inc
#endif
#if defined(NEO98_VOS)
// V\OS runs the runtime's Linux code, whose saved states ask the allocator of
// tools/host_state_alloc_linux.cpp for block sizes. This host keeps no saved
// states, as on Renku, so it doesn't replace malloc for them.
extern "C" size_t neo98_state_allocation_bytes(const void *) { return 0; }
#endif

int main(int argc, char **argv)
{
    LinuxHost::Options options;
    if (const int code = RenkuGameMachine::Command(argc, argv); code >= 0) return code;
    bool game = false; // a game machine keeps its own settings, not the Renku host's
    for (int i = 1; i + 1 < argc; ++i) game = game || !strcmp(argv[i], "--game-machine");
    if (game) { if (!RenkuGameMachine::Prepare(argc, argv, options)) return 2; }
    else RenkuSettings::Load(argc, argv, options);
    if (!LinuxHost::Parse(argc, argv, options)) { LinuxHost::Help(true); return 2; }
    if (options.help) { LinuxHost::Help(true); return 0; }
    RenkuDosMode::Begin(options);
    // Drive C: from the settings when neither the command line nor the
    // environment names one.
    bool named = getenv("NEO98_WIN98_ROOT") != nullptr;
    for (int i = 1; i < argc; ++i) named |= !strcmp(argv[i], "--drive-c") || !strcmp(argv[i], "--system-tree");
    if (const std::string path = MachinePath(); !named && !path.empty()) setenv("NEO98_WIN98_ROOT", path.c_str(), 1);
    Arguments arguments{argc, argv, options};
#if defined(NEO98_NO_UNICORN)
    // The direct engine's 4 GiB of guest addresses, before the Interface Kit
    // puts its shared memory there (Renku OS and V\OS alike).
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
