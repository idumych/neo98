// SPDX-License-Identifier: GPL-2.0-or-later
// The settings of the Renku OS host (tools/neo98_renku.cpp), as
// LinuxHost::Preferences of tools/host_settings_linux.h keeps them, without
// game machines: what the menu changed (scale, full screen, the network,
// Pause when focus is lost, the mouse wheel, the serial ports) and the host
// folders behind the drives (drive.D = ..., cdrom = ...; docs/HOST-DRIVES.md),
// in the format of tools/host_settings.h. One file, as on the Mac:
// ~/config/settings/Neo98/settings.ini (NEO98_SETTINGS_FILE names another).
// Read before the command line, which wins; written when the machine ends.
#pragma once
#include "host_menu.h"
#include "host_settings.h"
#include "linux_session.h"
#include <FindDirectory.h>
#include <Path.h>
#include <mutex>

namespace RenkuSettings
{
inline HostSettings::Settings saved;
inline std::vector<std::string> arguments;
// Load ran: a game machine keeps its own settings.ini, which Save must not
// write over with the Renku host's.
inline bool loaded = false;
// The main window's top left, as the window thread last saw it outside full
// screen and the seamless view; Save writes it.
inline std::mutex window_lock;
inline std::string window;
inline std::vector<char *> pointers;

// The options from the file, and argv with --drive and --cdrom for the
// saved folders that the command line does not name.
inline void Load(int &argc, char **&argv, LinuxHost::Options &options)
{
    loaded = true;
    if (const char *file = getenv("NEO98_SETTINGS_FILE"); file && *file) HostSettings::FileOverride() = file;
    else if (const char *folder = getenv("NEO98_SETTINGS_DIR"); folder && *folder)
        HostSettings::FileOverride() = std::string(folder) + "/settings.ini"; // the tests' own folder, as on Linux
    else if (BPath path; find_directory(B_USER_SETTINGS_DIRECTORY, &path, true) == B_OK && path.Append("Neo98/settings.ini") == B_OK)
        HostSettings::FileOverride() = path.Path();
    if (!HostSettings::Load(saved)) return;
    window = saved.window;
    options.scale = unsigned(saved.scale);
    options.fullscreen = saved.fullscreen;
    options.seamless = saved.seamless;
    options.offline = !saved.online;
    options.net_listen = saved.net_listen;
    options.pause_unfocused = saved.pause_unfocused;
    options.wheel_focus = saved.wheel_focus;
    for (unsigned port = 0; port < 4; ++port)
    {
        const auto name = "NEO98_COM" + std::to_string(port + 1);
        if (!getenv(name.c_str()) && !saved.com[port].empty()) setenv(name.c_str(), saved.com[port].c_str(), 1);
    }
    const auto drives = HostVolume::Scan(argc, argv);
    bool letters[26] = {}, cd = false;
    for (unsigned i = 0; i < drives.count; ++i) letters[drives.extra[i].letter - 'A'] = true;
    for (int i = 0; i < argc; ++i)
    {
        arguments.emplace_back(argv[i]);
        cd |= !strcmp(argv[i], "--cdrom");
    }
    for (char letter = 'D'; letter <= 'Z'; ++letter)
        if (!letters[letter - 'A'] && !saved.drives[letter - 'A'].empty() && HostSettings::IsDirectory(saved.drives[letter - 'A']))
        {
            arguments.insert(arguments.end(), {"--drive", std::string(1, letter) + "=" + saved.drives[letter - 'A']});
            letters[letter - 'A'] = true;
        }
    // A command-line CD always takes precedence over the saved medium.
    if (!cd && !saved.cdrom.empty() && !letters[4] && HostSettings::Exists(saved.cdrom))
        arguments.insert(arguments.end(), {"--cdrom", "E=" + saved.cdrom});
    for (auto &argument : arguments) pointers.push_back(argument.data());
    argc = int(pointers.size());
    pointers.push_back(nullptr);
    argv = pointers.data();
}
inline void Save(const HostMenu::State &state)
{
    if (!loaded) return;
    saved.scale = state.scale;
    saved.fullscreen = state.fullscreen;
    saved.seamless = state.seamless;
    {
        std::lock_guard<std::mutex> hold(window_lock);
        saved.window = window;
    }
    saved.online = state.online;
    saved.net_listen = state.net_listen;
    saved.pause_unfocused = state.pause_unfocused;
    saved.wheel_focus = state.wheel_focus;
    saved.cdrom = state.cdrom;
    saved.drives[3] = state.drive_d;
    for (unsigned port = 0; port < 4; ++port) saved.com[port] = state.com[port];
    if (!HostSettings::Save(saved)) fprintf(stderr, "Could not save settings: %s\n", HostSettings::File().c_str());
}
} // namespace RenkuSettings
