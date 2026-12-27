// SPDX-License-Identifier: GPL-2.0-or-later
// Renku OS (a Haiku fork): where neo98-host finds the DOS machine's core,
// as tools/host_dos_vm.cpp finds it beside the host on Linux through
// /proc/self/exe. renku_app.py puts libdosbox-pure.so beside neo98-host, a
// package puts it in lib/neo98 next to bin/.
#pragma once
#include <image.h>
#include <filesystem>
#include <string>

namespace HostDosRenku
{
inline std::string CorePath()
{
    image_info info;
    int32 cookie = 0;
    while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK)
    {
        if (info.type != B_APP_IMAGE) continue;
        const auto base = std::filesystem::path(info.name).parent_path();
        for (const char *relative : {"libdosbox-pure.so", "../lib/neo98/libdosbox-pure.so"})
        {
            const auto candidate = base / relative;
            if (std::filesystem::is_regular_file(candidate)) return candidate.string();
        }
        break;
    }
    return {};
}
} // namespace HostDosRenku
