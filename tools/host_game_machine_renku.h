// SPDX-License-Identifier: GPL-2.0-or-later
// Game machines on Renku OS (tools/host_game_machine.h): the command line
// of the Linux host (tools/host_game_machine_command_linux.h) and its start
// of a game machine (LinuxHost::Preferences::Load turns --game-machine FOLDER
// into the drives, layers and program of that machine). Nothing here needs
// Vulkan: a game machine is a second machine with write layers above the
// normal one's drives, which runs one program and ends with it, as
// neo98-host does with --exe.
//
// The File menu's "Open as game machine" and "Game machines" are in
// tools/neo98_renku.cpp and tools/host_dialogs_renku.h.
//
// shortcut: left out for now: their saved states (renku_app.py builds no
// state table), the Linux host's "Ask about game machines when opening",
// and a Renku launcher; the launcher is the Linux one (a .desktop file and
// a link to neo98-host).
#pragma once
#include "host_settings_linux.h"
#include <cstring>

namespace RenkuGameMachine
{
// --game-machine-create, -list, -delete: their exit code, or -1 for a
// command line that asks for none of them.
inline int Command(int argc, char **argv)
{
    return LinuxHost::GameMachineCommand(argc, argv);
}
// A start with --game-machine FOLDER: argc and argv become the Linux host's
// arguments for that machine. Any other start stays as it is, so the normal
// machine keeps the settings of the Renku host.
inline bool Prepare(int &argc, char **&argv, LinuxHost::Options &options)
{
    static LinuxHost::Preferences preferences; // argv points into it
    for (int i = 1; i + 1 < argc; ++i)
        if (!strcmp(argv[i], "--game-machine")) return preferences.Load(argc, argv, options);
    return true;
}
} // namespace RenkuGameMachine
