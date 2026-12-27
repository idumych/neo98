// SPDX-License-Identifier: GPL-2.0-or-later
// MS-DOS mode on the Renku host (tools/neo98_renku.cpp), as in
// tools/neo98_linux.cpp: Windows ended for it (the session end with
// X86::Application::SessionExitToDos), the host starts again with the
// program alone (NEO98_DOS_MODE, NEO98_DOS_MODE_COMMAND), and when that has
// ended Windows boots again. And the DOS program settings the HostMenu asks
// for (Action::DosSettings), as there. (The host includes src/x86_app.h with
// its private members open.)
#pragma once
#include "../src/dos_vm.h"
#include "../src/user.h"
#include "../src/x86_app.h"
#include "linux_session.h"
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
} // namespace RenkuDosMode
