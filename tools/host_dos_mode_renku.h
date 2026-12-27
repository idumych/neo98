// SPDX-License-Identifier: GPL-2.0-or-later
// MS-DOS mode on the Renku host (tools/neo98_renku.cpp), as in
// tools/neo98_linux.cpp: Windows ended for it (the session end with
// X86::Application::SessionExitToDos), the host starts again with the
// program alone (NEO98_DOS_MODE, NEO98_DOS_MODE_COMMAND), and when that has
// ended Windows boots again. And the DOS program settings the HostMenu asks
// for (Action::DosSettings), and the alert of a DOS program that failed, as
// there. (The host includes src/x86_app.h with its private members open.)
#pragma once
#include "../src/dos_vm.h"
#include "../src/user.h"
#include "../src/x86_app.h"
#include "host_menu_renku.h"
#include "linux_session.h"
#include <Alert.h>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

namespace RenkuDosMode
{
// Before the session: the start in MS-DOS mode, the program in place of the shell.
inline void Begin(LinuxHost::Options &options)
{
    if (const char *program = getenv("NEO98_DOS_MODE"); program && *program)
    {
        options.exe = program;
        const char *line = getenv("NEO98_DOS_MODE_COMMAND");
        options.command = line ? line : "";
        unsetenv("NEO98_DOS_MODE");
        unsetenv("NEO98_DOS_MODE_COMMAND");
        X86::Application::SetDosModeBoot(true);
        printf("NEO98 HOST MS-DOS mode: %s\n", options.exe.c_str());
        fflush(stdout);
    }
    DosVm::EndWithProgram(X86::Application::DosModeBoot());
}
// After the machine's loop. Windows ended for MS-DOS mode (`code`, the
// session's end code): the next start is that of the program. The program of
// MS-DOS mode ended (not the menu's Quit): Windows starts again. True when
// the host starts again.
inline bool End(LinuxHost::Session &session, bool exitwindows, unsigned code, bool quit)
{
    if (exitwindows && code == X86::Application::SessionExitToDos && *X86::Application::DosModeProgram())
    {
        setenv("NEO98_DOS_MODE", X86::Application::DosModeProgram(), 1);
        setenv("NEO98_DOS_MODE_COMMAND", X86::Application::DosModeCommand(), 1);
    }
    if (!X86::Application::DosModeBoot() || quit ||
        (session.app->Status() != X86::Application::Exited && session.app->Status() != X86::Application::Failed))
        return false;
    printf("NEO98 HOST MS-DOS mode ends; Windows starts again\n");
    fflush(stdout);
    return true;
}
// The property sheet of the DOS program `path` (a host file, or a guest path
// such as C:\GAME.EXE; empty: the DOS window in front). `map` gives a host
// file its guest path, mounting its folder when needed.
inline void Settings(X86::Application &app, std::string path,
                     const std::function<bool(const std::string &, std::string &)> &map)
{
    const unsigned owner = User::GetForegroundWindow();
    const char *active = X86::Application::DosSettingsPath(owner);
    if (path.empty() && active) path = active;
    if (path.empty()) return;
    if (path.size() < 2 || path[1] != ':')
    {
        std::string guest;
        if (!map(path, guest)) return;
        path = guest;
    }
    app.RequestDosSettings(path.c_str(), active && path == active ? owner : 0);
}
// A DOS program that failed to start or ended with an error: an alert with
// Close, Settings… and Restart, as the GTK dialog of tools/neo98_linux.cpp.
// NEO98_DOS_FAILURE_ACTION=settings or retry answers it for the tests.
class Failures
{
    std::mutex lock;
    std::vector<std::pair<std::string, std::string>> failed, retry;

  public:
    Failures()
    {
        X86::Application::SetDosFailureHook(this, [](void *context, const char *path, const char *error) {
            auto &self = *static_cast<Failures *>(context);
            std::lock_guard<std::mutex> hold(self.lock);
            self.failed.emplace_back(path, error);
        });
    }
    ~Failures() { X86::Application::SetDosFailureHook(nullptr, nullptr); }
    // On the machine's thread, once a turn.
    void Pump(LinuxHost::Session &session)
    {
        std::vector<std::pair<std::string, std::string>> now, again;
        {
            std::lock_guard<std::mutex> hold(lock);
            now.swap(failed);
            again.swap(retry);
        }
        const char *action = getenv("NEO98_DOS_FAILURE_ACTION");
        for (const auto &failure : now)
        {
            printf("NEO98 HOST DOS failure %s: %s\n", failure.first.c_str(), failure.second.c_str());
            fflush(stdout);
            if (action && !strcmp(action, "settings")) session.app->RequestDosSettings(failure.first.c_str());
            else if (action && !strcmp(action, "retry")) again.push_back(failure);
            // Without a screen (SDL_VIDEODRIVER=dummy, the tests) no alert
            // takes the focus from the machine, as the Linux host has no GTK window then.
            else if (!action && !(getenv("SDL_VIDEODRIVER") && !strcmp(getenv("SDL_VIDEODRIVER"), "dummy")))
                std::thread([this, failure] {
                    auto *alert = new BAlert("DOS program", failure.second.c_str(), "Close", "Settings…", "Restart",
                                             B_WIDTH_AS_USUAL, B_STOP_ALERT);
                    alert->SetShortcut(0, B_ESCAPE);
                    const int32 answer = alert->Go();
                    if (answer == 1) HostMenu::Post({HostMenu::Action::DosSettings, 0, failure.first});
                    std::lock_guard<std::mutex> hold(lock);
                    if (answer == 2) retry.push_back(failure);
                }).detach();
        }
        for (const auto &failure : again)
        {
            // The program again, and a message that wakes the machine for it.
            X86::Application::RequestOpen(failure.first.c_str());
            unsigned windows[User::WindowCapacity], count = 0;
            if (User::WindowSnapshot(0, windows, User::WindowCapacity, count))
                for (unsigned i = 0; i < count; ++i)
                    if (User::WindowProcess(windows[i]) == session.app->process_id)
                    {
                        User::PostMessage(windows[i], 0, 0, 0);
                        break;
                    }
        }
    }
};
} // namespace RenkuDosMode
