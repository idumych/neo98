// SPDX-License-Identifier: GPL-2.0-or-later
// The small windows of the Renku OS host's menu bar (tools/neo98_renku.cpp),
// in the place of the GTK dialogs of tools/host_gtk_linux.h. Each one only
// posts a HostMenu::Request; the machine's thread does the rest.
#pragma once
#include "host_menu_renku.h"
#include <Button.h>
#include <LayoutBuilder.h>
#include <StringView.h>
#include <TextControl.h>
#include <Window.h>
#include <string>

namespace HostDialogsRenku
{
// Drives > Serial ports > COMn…: where the port leads (ComDialog on Linux).
class ComWindow final : public BWindow
{
    enum : uint32 { Apply = 'capl' };
    unsigned port;
    BTextControl *entry;

  public:
    ComWindow(BWindow *parent, unsigned port, const char *current)
        : BWindow(BRect(0, 0, 0, 0), ("COM" + std::to_string(port)).c_str(), B_TITLED_WINDOW_LOOK,
                  B_FLOATING_SUBSET_WINDOW_FEEL,
                  B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE),
          port(port)
    {
        AddToSubset(parent);
        entry = new BTextControl(nullptr, current, nullptr);
        entry->SetExplicitMinSize(BSize(be_plain_font->StringWidth("m") * 32, B_SIZE_UNSET));
        auto *apply = new BButton("Apply", new BMessage(Apply));
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_INSETS)
            .Add(new BStringView(nullptr, "Device or TCP endpoint, for example tcp:127.0.0.1:7898."))
            .Add(new BStringView(nullptr, "Leave empty to disconnect."))
            .Add(entry)
            .AddGroup(B_HORIZONTAL)
                .AddGlue()
                .Add(new BButton("Cancel", new BMessage(B_QUIT_REQUESTED)))
                .Add(apply)
            .End();
        SetDefaultButton(apply);
        entry->MakeFocus();
        CenterIn(parent->Frame());
    }
    void MessageReceived(BMessage *message) override
    {
        if (message->what != Apply) { BWindow::MessageReceived(message); return; }
        HostMenu::Post({HostMenu::Action::ComPort, int(port), entry->Text()});
        Quit();
    }
};
} // namespace HostDialogsRenku
