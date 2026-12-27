// SPDX-License-Identifier: GPL-2.0-or-later
// The setup assistant of the Renku OS host (tools/neo98_renku.cpp), the
// window of LinuxSetup::FirstRun in tools/host_setup_linux.h: it shows instead
// of the machine while no Windows 98 folder is set up. A folder that a Neo98
// setup made already (it has .neo98-setup.json) is used where it is. Anything
// else, a folder off a PC, a ZIP or an ISO, goes to tools/linux_setup.py as
// on Linux, with the product key on its standard input; an ISO installs in
// QEMU (tools/setup_win98.py).
// Python 3, QEMU, mtools, cabextract and tesseract come from HaikuPorts;
// without python3 the assistant says what to install instead of running
// setup, and setup_win98.py names the other tools it misses.
// shortcut: no live picture of Windows Setup.
#pragma once
#include "host_settings.h"
#include <Application.h>
#include <Button.h>
#include <FilePanel.h>
#include <FindDirectory.h>
#include <LayoutBuilder.h>
#include <Path.h>
#include <ScrollView.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <Window.h>
#include <image.h>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace RenkuSetup
{
inline bool Valid(const std::string &root)
{
    for (const char *name : {"WINDOWS/EXPLORER.EXE", "WINDOWS/SYSTEM.DAT", "WINDOWS/USER.DAT", "WINDOWS/FONTS/VGAFIX.FON"})
        if (!std::filesystem::is_regular_file(std::filesystem::path(root) / name)) return false;
    return true;
}
inline std::string SettingsFolder()
{
    BPath path;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &path, true) != B_OK) return {};
    path.Append("Neo98");
    return path.Path();
}
// Whether the assistant comes first, as FirstRun decides on Linux: nothing
// names a Windows 98 folder that is there, or --setup-linux asks for it.
inline bool Needed(int argc, char **argv)
{
    bool force = false;
    for (int i = 1; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--setup-linux")) force = true;
        if (!strcmp(argv[i], "--drive-c") || !strcmp(argv[i], "--system-tree") || !strcmp(argv[i], "--game-machine") ||
            !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h"))
            return false;
    }
    const char *root = getenv("NEO98_WIN98_ROOT");
    return force || !root || !Valid(root);
}
inline std::string Script()
{
    if (const char *path = getenv("NEO98_SETUP_SCRIPT"); path && *path) return path;
    // This program's file (HostSettings::Executable reads /proc, which Renku OS has not).
    std::filesystem::path exe;
#if defined(NEO98_VOS)
    exe = HostSettings::Executable(); // V\OS has /proc
#else
    image_info image;
    for (int32 cookie = 0; get_next_image_info(B_CURRENT_TEAM, &cookie, &image) == B_OK;)
        if (image.type == B_APP_IMAGE) { exe = std::filesystem::absolute(image.name); break; }
#endif
    // The package's apps/Neo98/Neo98 with the scripts in data/neo98, a bin/ program, then a build tree.
    for (const char *relative : {"../../data/neo98/setup/tools/linux_setup.py", "../data/neo98/setup/tools/linux_setup.py"})
        if (const auto packaged = exe.parent_path() / relative; std::filesystem::is_regular_file(packaged))
            return packaged.string();
    return (exe.parent_path() / "../../tools/linux_setup.py").string();
}
inline std::string Program(const char *name)
{
    const char *path = getenv("PATH");
    for (std::string list = path ? path : "", folder; !list.empty();)
    {
        const auto colon = list.find(':');
        folder = list.substr(0, colon);
        list = colon == std::string::npos ? "" : list.substr(colon + 1);
        if (!folder.empty() && access((folder + "/" + name).c_str(), X_OK) == 0) return folder + "/" + name;
    }
    return {};
}

class Window final : public BWindow
{
    enum : uint32 { PickFolder = 'spfo', PickImage = 'spim', Picked = 'spck', Start = 'sstr', Output = 'sout', Ended = 'send' };
    BTextControl *source, *target, *key;
    BTextView *log;
    BButton *start, *pick_folder, *pick_image;
    std::unique_ptr<BFilePanel> panel;
    pid_t child = -1;
    std::function<void(const std::string &)> done;

    void Append(const std::string &text)
    {
        log->Insert(log->TextLength(), text.c_str(), int32(text.size()));
        log->ScrollToOffset(log->TextLength());
        printf("%s", text.c_str());
        fflush(stdout);
    }
    void Busy(bool busy)
    {
        for (BControl *control : {(BControl *)source, (BControl *)target, (BControl *)start, (BControl *)pick_folder, (BControl *)pick_image})
            control->SetEnabled(!busy);
    }
    // tools/linux_setup.py as on Linux; its lines go into the log.
    void Run(const std::string &from, const std::string &to, const std::string &python)
    {
        const std::string mode = std::filesystem::is_directory(from) ? "import" : "auto";
        std::vector<std::string> args{python, "-u", Script(), mode, from, "--target", to, "--work",
                                      std::filesystem::path(to).parent_path().string() + "/setup"};
        int input[2], output[2];
        if (pipe(input) || pipe(output)) { Append("Could not start setup.\n"); return; }
        std::vector<char *> command;
        for (auto &argument : args) command.push_back(argument.data());
        command.push_back(nullptr);
        child = fork();
        if (child == 0)
        {
            dup2(input[0], 0);
            dup2(output[1], 1);
            dup2(output[1], 2);
            close(input[1]);
            close(output[0]);
            execv(command[0], command.data());
            _exit(127);
        }
        close(input[0]);
        close(output[1]);
        if (child < 0) { close(input[1]); close(output[0]); Append("Could not start setup.\n"); return; }
        std::string secret = key->Text();
        secret += '\n';
        if (mode == "auto")
        {
            signal(SIGPIPE, SIG_IGN);
            const ssize_t sent = write(input[1], secret.data(), secret.size());
            (void)sent;
        }
        std::fill(secret.begin(), secret.end(), '\0');
        key->SetText("");
        close(input[1]);
        Busy(true);
        BMessenger self(this);
        std::thread([self, fd = output[0], pid = child, to] {
            char bytes[4096];
            for (ssize_t count; (count = read(fd, bytes, sizeof bytes)) > 0;)
            {
                BMessage line(Output);
                line.AddString("text", std::string(bytes, size_t(count)).c_str());
                self.SendMessage(&line);
            }
            close(fd);
            int status = 0;
            waitpid(pid, &status, 0);
            BMessage ended(Ended);
            ended.AddInt32("status", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            ended.AddString("target", to.c_str());
            self.SendMessage(&ended);
        }).detach();
    }
    void Begin()
    {
        const std::string from = source->Text(), to = target->Text();
        if (from.empty()) { Append("Choose a Windows 98 folder, or an ISO, ZIP or 7z file.\n"); return; }
        // A machine of an earlier Neo98 setup is used where it is, as on Linux.
        if (Valid(from) && std::filesystem::is_regular_file(LegacyData::ReadPath(from + "/.neo98-setup.json")))
        {
            Append("Using the Windows 98 folder " + from + "\n");
            done(from);
            return;
        }
        const std::string python = Program("python3");
        if (python.empty())
        {
#if defined(NEO98_VOS)
            Append(std::filesystem::is_directory(from)
                       ? "Importing a Windows folder of a PC needs Python 3. Install it in Terminal with "
                         "\"sudo apt install python3\" and click Start again.\n"
                       : "Installing Windows 98 from an ISO needs Python 3, QEMU, mtools, cabextract and tesseract. "
                         "Install them in Terminal with \"sudo apt install python3 qemu-system-x86 mtools cabextract "
                         "tesseract-ocr\" and click Start again.\n");
#else
            Append(std::filesystem::is_directory(from)
                       ? "Importing a Windows folder of a PC needs Python 3. Install it in Terminal with "
                         "\"pkgman install python3.14\" and click Start again.\n"
                       : "Installing Windows 98 from an ISO needs Python 3, QEMU, mtools, cabextract and tesseract. "
                         "Install them in Terminal with \"pkgman install python3.14 qemu mtools cabextract tesseract "
                         "tesseract_data_eng\" and click Start again.\n");
#endif
            return;
        }
        Run(from, to, python);
    }

  public:
    // `chosen` gets the Windows 98 folder once there is one.
    explicit Window(std::function<void(const std::string &)> chosen)
        : BWindow(BRect(0, 0, 0, 0), "Set up Neo98", B_TITLED_WINDOW, B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS),
          done(std::move(chosen))
    {
        source = new BTextControl("Source:", "", nullptr);
        // ~/config/data is the packages' and read-only; machines go to the non-packaged data.
        // V\OS has no packaged data: its ~/config/data is the user's own.
        BPath data;
#if defined(NEO98_VOS)
        const directory_which machines = B_USER_DATA_DIRECTORY;
#else
        const directory_which machines = B_USER_NONPACKAGED_DATA_DIRECTORY;
#endif
        const std::string base = find_directory(machines, &data, true) == B_OK ? data.Path() : SettingsFolder();
        target = new BTextControl("Destination:", (base + "/Neo98/Machines/Windows98").c_str(), nullptr);
        key = new BTextControl("Product key:", "", nullptr);
        key->TextView()->HideTyping(true);
        key->TextView()->SetMaxBytes(64);
        log = new BTextView("log");
        log->MakeEditable(false);
        log->SetWordWrap(true);
        auto *scroll = new BScrollView("log scroll", log, 0, false, true);
        scroll->SetExplicitMinSize(BSize(be_plain_font->StringWidth("m") * 40, be_plain_font->Size() * 12));
        pick_folder = new BButton("Choose an existing folder" B_UTF8_ELLIPSIS, new BMessage(PickFolder));
        pick_image = new BButton("Choose an ISO, ZIP or 7z file" B_UTF8_ELLIPSIS, new BMessage(PickImage));
        start = new BButton("Start", new BMessage(Start));
        auto *intro = new BTextView("intro");
        intro->SetText("Choose your Windows 98 installation folder or import it from a ZIP archive. "
                       "Neo98 can install a new machine from a Windows 98 SE ISO, including one inside a ZIP or 7z "
                       "archive; only that needs the product key.");
        intro->MakeEditable(false);
        intro->MakeSelectable(false);
        intro->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
        intro->SetWordWrap(true);
        // A wrapping text view has no height of its own for the layout: three lines.
        intro->SetExplicitMinSize(BSize(B_SIZE_UNSET, intro->LineHeight(0) * 3 + 4));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_INSETS)
            .Add(intro)
            .AddGroup(B_HORIZONTAL).Add(pick_folder).Add(pick_image).End()
            .AddGrid()
                .AddTextControl(source, 0, 0)
                .AddTextControl(target, 0, 1)
                .AddTextControl(key, 0, 2)
            .End()
            .Add(scroll)
            .AddGroup(B_HORIZONTAL).AddGlue().Add(new BButton("Quit", new BMessage(B_QUIT_REQUESTED))).Add(start).End();
        // Wide enough for the whole suggested destination (HIG: fields fit typical input).
        target->CreateTextViewLayoutItem()->SetExplicitMinSize(
            BSize(be_plain_font->StringWidth(target->Text()) + be_plain_font->StringWidth("mmm"), B_SIZE_UNSET));
        SetDefaultButton(start);
        ResizeToPreferred();
        CenterOnScreen();
        // Test input follows the buttons' way, as NEO98_LINUX_SETUP_SOURCE on Linux.
        if (const char *test = getenv("NEO98_LINUX_SETUP_SOURCE"))
        {
            source->SetText(test);
            if (const char *to = getenv("NEO98_LINUX_SETUP_TARGET")) target->SetText(to);
            PostMessage(Start);
        }
    }
    void MessageReceived(BMessage *message) override
    {
        switch (message->what)
        {
        case PickFolder:
        case PickImage:
        {
            BMessage picked(Picked);
            const bool folder = message->what == PickFolder;
            panel.reset(new BFilePanel(B_OPEN_PANEL, new BMessenger(this), nullptr, folder ? B_DIRECTORY_NODE : B_FILE_NODE,
                                       false, &picked));
            panel->Window()->SetTitle(folder ? "Choose a Windows 98 folder" : "Choose an ISO, ZIP or 7z file");
            panel->Show();
            break;
        }
        case Picked:
            if (entry_ref ref; message->FindRef("refs", &ref) == B_OK) source->SetText(BPath(&ref).Path());
            break;
        case Start: Begin(); break;
        case Output: Append(message->GetString("text", "")); break;
        case Ended:
        {
            child = -1;
            Busy(false);
            const int status = message->GetInt32("status", -1);
            const std::string to = message->GetString("target", "");
            if (status == 0 && Valid(to)) { done(to); break; }
            Append(status == 3 ? "Windows Setup did not accept the product key. Check it and click Start again.\n"
                               : "Setup failed. See the message above for details.\n");
            break;
        }
        default: BWindow::MessageReceived(message);
        }
    }
    bool QuitRequested() override
    {
        if (child > 0) kill(child, SIGTERM);
        be_app->PostMessage(B_QUIT_REQUESTED);
        return true;
    }
};

// The folder becomes the machine of every later start (machine-path, as on Linux).
inline bool Remember(const std::string &folder)
{
    std::error_code error;
    const std::string chosen = std::filesystem::canonical(folder, error).string();
    if (error || !HostSettings::MakeDirectories(SettingsFolder())) return false;
    const std::string config = SettingsFolder() + "/machine-path", temporary = config + "." + std::to_string(getpid());
    {
        std::ofstream file(temporary);
        file << chosen << '\n';
        if (!file) return false;
    }
    if (rename(temporary.c_str(), config.c_str())) { unlink(temporary.c_str()); return false; }
    setenv("NEO98_WIN98_ROOT", chosen.c_str(), 1);
    return true;
}
} // namespace RenkuSetup
