// SPDX-License-Identifier: GPL-2.0-or-later
// The file types of Windows on VitruvianOS (V\OS), for tools/neo98_renku.cpp
// with NEO98_VOS: what packaging/renku/neo98-file-types adds with setmime on
// Renku OS. V\OS 0.7's setmime doesn't install a new type ("Entry not found"),
// and a package's postinst runs as root, away from the user's MIME database
// (~/config/settings/mime_db), so the app adds the types at its start through
// BMimeType. A type that is there already keeps what it has; a type nobody
// opens yet gets Neo98 as its application.
#pragma once
#include <Message.h>
#include <Mime.h>

namespace HostFileTypesVos
{
inline void Install(const char *signature)
{
    static const struct
    {
        const char *type, *description, *extensions[3];
    } types[] = {
        {"application/x-ms-dos-executable", "Windows program", {"exe", "com"}},
        {"application/x-ms-shortcut", "Windows shortcut", {"lnk"}},
        {"application/x-neo98-pif", "Windows program information", {"pif"}},
        {"application/x-bat", "Windows batch file", {"bat"}},
        {"application/x-cue", "CD image cue sheet", {"cue"}},
    };
    for (const auto &entry : types)
    {
        BMimeType type(entry.type);
        if (type.InitCheck() != B_OK) continue;
        if (!type.IsInstalled()) type.Install();
        if (!type.IsInstalled()) continue;
        // Each part on its own: a type an earlier start left half made gets the rest.
        BMessage extensions;
        if (type.GetFileExtensions(&extensions) != B_OK || extensions.IsEmpty())
        {
            extensions.MakeEmpty();
            for (const char *extension : entry.extensions)
                if (extension) extensions.AddString("extensions", extension);
            type.SetFileExtensions(&extensions);
        }
        char description[B_MIME_TYPE_LENGTH];
        if (type.GetShortDescription(description) != B_OK || !description[0]) type.SetShortDescription(entry.description);
        char preferred[B_MIME_TYPE_LENGTH];
        if (type.GetPreferredApp(preferred) != B_OK || !preferred[0]) type.SetPreferredApp(signature);
    }
}
} // namespace HostFileTypesVos
