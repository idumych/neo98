// SPDX-License-Identifier: GPL-2.0-or-later
// The test switches of the Renku host (tools/neo98_renku.cpp), as the Linux
// host has them, so the host tests (tools/test_dos_*_host.py and others) run
// against neo98-host on Renku: the script NEO98_HOST_INPUT of
// tools/host_input_linux.h, with its steps and its lines on stdout, the menu=
// steps through HostMenu::Perform, and NEO98_HOST_DEADLINE=seconds.
// The machine's thread calls Pump once a turn, before the guest runs.
//
// shortcut: the steps that need the SDL or GTK host (sdlkey=, menu=shortcut=,
// resize=, pb*=) and saved states are left out; a script with them says
// "Unknown Linux test input". A game machine ends headless with its first
// program too.
#pragma once
#include "host_input_linux.h"
#include "host_menu_renku.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace HostMenu
{
// The names of tools/host_menu_linux.h's Perform (the identifiers of the Mac
// menu bar included), queued as a click on the menu item would queue it.
inline bool Perform(const char *name, const char *path)
{
    if (!name) return false;
    std::string action = name;
    static const std::pair<const char *, const char *> mac[] = {
        {"scale-1", "scale1"}, {"scale-2", "scale2"}, {"cdrom-insert", "cdrom"}, {"cdrom-eject", "eject"},
        {"edit-cut", "cut"}, {"edit-copy", "copy"}, {"edit-paste", "paste"}, {"open-program", "open"}};
    for (const auto &[from, to] : mac)
        if (action == from) { action = to; break; }
    Request request;
    if (action == "pause") request.action = Action::Pause;
    else if (action == "reboot") request.action = Action::Reboot;
    else if (action == "report") request.action = Action::Report;
    else if (action == "open-normal") { request.action = Action::Open; request.value = 1; }
    else if (action == "dos-settings" || action == "dos-settings-file") request.action = Action::DosSettings;
    else if (action == "quit") request.action = Action::Quit;
    else if (action == "open") request.action = Action::Open;
    else if (action == "drive-d") request.action = Action::ChooseDriveD;
    else if (action == "cdrom") request.action = Action::InsertCdrom;
    else if (action == "eject") request.action = Action::EjectCdrom;
    else if (action == "fullscreen") request.action = Action::Fullscreen;
    else if (action == "scale1" || action == "scale2") { request.action = Action::Scale; request.value = action == "scale2" ? 2 : 1; }
    else if (action == "ctrl-alt-delete") request.action = Action::CtrlAltDelete;
    else if (action == "pause-unfocused") request.action = Action::PauseUnfocused;
    else if (action == "wheel-focus") request.action = Action::WheelFocus;
    else if (action == "start-menu") request.action = Action::StartMenu;
    else if (action == "cut" || action == "copy" || action == "paste")
    { request.action = Action::Edit; request.value = action == "cut" ? 'X' : action == "copy" ? 'C' : 'V'; }
    else if (action.size() == 4 && action.compare(0, 3, "com") == 0 && action[3] >= '1' && action[3] <= '4')
    { request.action = Action::ComPort; request.value = action[3] - '0'; }
    else return false;
    request.path = path ? path : "";
    Post(request);
    return true;
}
} // namespace HostMenu

namespace RenkuScript
{
class Script
{
    LinuxHost::Script steps;
    const char *deadline = getenv("NEO98_HOST_DEADLINE");
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    // SDL_VIDEODRIVER=dummy, the tests' "no screen": as on Linux and the Mac
    // nobody can close the window, so the host ends when its first program has.
    const bool headless = getenv("SDL_VIDEODRIVER") && !strcmp(getenv("SDL_VIDEODRIVER"), "dummy");

  public:
    bool expired = false; // NEO98_HOST_DEADLINE has passed
    // False once NEO98_HOST_DEADLINE has passed, or headless the first
    // program has ended: the host ends, as on Linux.
    bool Pump(LinuxHost::Session &session)
    {
        if (headless && (session.app->Status() == X86::Application::Exited ||
                         session.app->Status() == X86::Application::Failed))
            return false;
        steps.Pump(session);
        if (deadline && *deadline &&
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() >= strtod(deadline, nullptr))
        {
            printf("NEO98 HOST deadline %s s reached\n", deadline);
            fflush(stdout);
            deadline = nullptr;
            return !(expired = true);
        }
        return true;
    }
};
} // namespace RenkuScript
