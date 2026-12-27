// SPDX-License-Identifier: GPL-2.0-or-later
// The small windows of the Renku OS host's menu bar (tools/neo98_renku.cpp),
// in the place of the GTK dialogs of tools/host_gtk_linux.h. Each one only
// posts a HostMenu::Request; the machine's thread does the rest.
#pragma once
#include "host_menu_renku.h"
#include <Box.h>
#include <Button.h>
#include <CheckBox.h>
#include <LayoutBuilder.h>
#include <StringView.h>
#include <TextControl.h>
#include <Window.h>
#include <string>
#include <vector>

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

// File > Settings…: the toggles of the Linux host's settings dialog that
// this host has, and the host folders behind the drives
// (docs/HOST-DRIVES.md). Changes apply at once; the machine saves them when
// it ends (tools/host_settings_renku.h). `ShowState` takes the machine's
// state message (SendState in tools/neo98_renku.cpp); `choose` is the
// message that asks the main window for a folder panel.
class SettingsWindow final : public BWindow
{
    enum : uint32 { Toggle = 'stgl', ChooseD = 'schd' };
    BMessenger main;
    BMessage choose;
    BCheckBox *pause_unfocused, *wheel_focus, *online, *listen;
    BTextControl *drive_d, *cdrom;

    BCheckBox *Check(const char *label, HostMenu::Action action)
    {
        auto *message = new BMessage(Toggle);
        message->AddInt32("action", int32(action));
        return new BCheckBox(label, message);
    }
    BTextControl *Shown(const char *label)
    {
        auto *control = new BTextControl(label, "", nullptr);
        control->SetEnabled(false);
        control->SetExplicitMinSize(BSize(be_plain_font->StringWidth("m") * 28, B_SIZE_UNSET));
        return control;
    }

  public:
    SettingsWindow(BWindow *parent, const BMessage &choose)
        : BWindow(BRect(0, 0, 0, 0), "Settings", B_TITLED_WINDOW,
                  B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE),
          main(parent), choose(choose)
    {
        pause_unfocused = Check("Pause when focus is lost", HostMenu::Action::PauseUnfocused);
        wheel_focus = Check("Mouse wheel scrolls the focused window", HostMenu::Action::WheelFocus);
        online = Check("Network connected", HostMenu::Action::Network);
        listen = Check("Allow LAN connections for new game ports", HostMenu::Action::NetworkListen);
        drive_d = Shown("Drive D:");
        cdrom = Shown("CD-ROM:");
        auto *machine = new BBox("machine");
        machine->SetLabel("Machine");
        BLayoutBuilder::Group<>(machine, B_VERTICAL, 0)
            .SetInsets(B_USE_DEFAULT_SPACING, B_USE_BIG_SPACING, B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
            .Add(pause_unfocused).Add(wheel_focus).Add(online).Add(listen);
        auto *drives = new BBox("drives");
        drives->SetLabel("Drives");
        BLayoutBuilder::Grid<>(drives, B_USE_SMALL_SPACING, B_USE_SMALL_SPACING)
            .SetInsets(B_USE_DEFAULT_SPACING, B_USE_BIG_SPACING, B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
            .AddTextControl(drive_d, 0, 0)
            .Add(new BButton("Choose" B_UTF8_ELLIPSIS, new BMessage(ChooseD)), 2, 0)
            .AddTextControl(cdrom, 0, 1);
        BLayoutBuilder::Group<>(this, B_VERTICAL)
            .SetInsets(B_USE_WINDOW_INSETS)
            .Add(machine)
            .Add(drives)
            .Add(new BStringView(nullptr, "Changes apply immediately and are saved for this machine."));
        CenterIn(parent->Frame());
    }
    void ShowState(const BMessage *state)
    {
        pause_unfocused->SetValue(state->GetBool("pause_unfocused"));
        wheel_focus->SetValue(state->GetBool("wheel_focus"));
        online->SetValue(state->GetBool("online"));
        listen->SetValue(state->GetBool("listen_any"));
        drive_d->SetText(state->GetString("drive_d", ""));
        cdrom->SetText(state->GetString("cdrom", ""));
    }
    void MessageReceived(BMessage *message) override
    {
        if (message->what == ChooseD) { main.SendMessage(&choose); return; }
        if (message->what != Toggle) { BWindow::MessageReceived(message); return; }
        BCheckBox *box = nullptr;
        message->FindPointer("source", (void **)&box);
        HostMenu::Post({HostMenu::Action(message->GetInt32("action", 0)), box ? int(box->Value()) : 0});
    }
};
// Machine > Game machines: one button for each, which starts it, as on
// Linux; a machine that runs is shown but cannot start again.
struct Game
{
    std::string name, folder;
    bool running = false;
};
class GameListWindow final : public BWindow
{
  public:
    explicit GameListWindow(const std::vector<Game> &games)
        : BWindow(BRect(0, 0, 300, 100), "Game machines", B_TITLED_WINDOW,
                  B_NOT_ZOOMABLE | B_NOT_RESIZABLE | B_AUTO_UPDATE_SIZE_LIMITS | B_CLOSE_ON_ESCAPE)
    {
        auto layout = BLayoutBuilder::Group<>(this, B_VERTICAL).SetInsets(B_USE_WINDOW_SPACING);
        if (games.empty()) layout.Add(new BStringView(nullptr, "No game machines yet. Choose File, Open as game machine."));
        for (const auto &game : games)
        {
            auto *message = new BMessage(Launch);
            message->AddString("folder", game.folder.c_str());
            auto *button = new BButton((game.name + (game.running ? " (running)" : "")).c_str(), message);
            button->SetEnabled(!game.running);
            button->SetExplicitMaxSize(BSize(B_SIZE_UNLIMITED, B_SIZE_UNSET));
            layout.Add(button);
        }
        auto *close = new BButton("Close", new BMessage(B_QUIT_REQUESTED));
        layout.AddGroup(B_HORIZONTAL).AddGlue().Add(close).End();
        SetDefaultButton(close);
        CenterOnScreen();
    }
    void MessageReceived(BMessage *message) override
    {
        if (message->what != Launch) return BWindow::MessageReceived(message);
        HostMenu::Post({HostMenu::Action::GameLaunch, 0, message->GetString("folder", "")});
        Quit();
    }

  private:
    enum : uint32 { Launch = 'ngml' };
};
} // namespace HostDialogsRenku
