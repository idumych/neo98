// SPDX-License-Identifier: GPL-2.0-or-later
// The clipboard of Renku OS (be_clipboard) for the clipboard of the guest,
// src/host_clipboard.h, in the place of tools/host_clipboard_gtk_linux.h.
// Text travels as "text/plain" in UTF-8, files as "refs". The window's
// thread hears that be_clipboard changed (B_CLIPBOARD_CHANGED) and reads it
// into a copy; the machine's thread offers that copy to Windows and puts
// what a Windows program copied on be_clipboard, between two turns of the
// guest, as the Linux host does from its loop.
// shortcut: no pictures yet, either way (Linux has CF_DIB <-> PNG).
#pragma once
#include "../src/host_clipboard.h"
#include <Clipboard.h>
#include <Entry.h>
#include <Path.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace HostClipboardRenku
{
// UTF-8 to UTF-16 with CR LF line ends, as Windows keeps text.
inline std::u16string ToGuestText(const char *text, size_t size)
{
    std::u16string out;
    for (size_t i = 0; i < size;)
    {
        const unsigned char lead = text[i];
        unsigned code = lead, extra = 0;
        if (lead >= 0xf0) { code = lead & 7; extra = 3; }
        else if (lead >= 0xe0) { code = lead & 15; extra = 2; }
        else if (lead >= 0xc0) { code = lead & 31; extra = 1; }
        else if (lead >= 0x80) code = 0xfffd;
        ++i;
        for (; extra && i < size && (text[i] & 0xc0) == 0x80; --extra, ++i) code = code << 6 | (text[i] & 0x3f);
        if (extra) code = 0xfffd;
        if (code == '\r' || code == '\n')
        {
            out += u"\r\n";
            if (code == '\r' && i < size && text[i] == '\n') ++i;
        }
        else if (code >= 0x10000)
        {
            out += char16_t(0xd800 + ((code - 0x10000) >> 10));
            out += char16_t(0xdc00 + ((code - 0x10000) & 0x3ff));
        }
        else if (code) out += char16_t(code);
    }
    return out;
}
// UTF-16 of Windows to UTF-8 with LF line ends.
inline std::string ToHostText(const uint16_t *text, unsigned count)
{
    std::string out;
    for (unsigned i = 0; i < count; ++i)
    {
        unsigned code = text[i];
        if (code == '\r' && i + 1 < count && text[i + 1] == '\n') continue;
        if (code >= 0xd800 && code < 0xdc00 && i + 1 < count && text[i + 1] >= 0xdc00 && text[i + 1] < 0xe000)
            code = 0x10000 + ((code - 0xd800) << 10) + (text[++i] - 0xdc00);
        if (code < 0x80) out += char(code);
        else if (code < 0x800) { out += char(0xc0 | code >> 6); out += char(0x80 | (code & 0x3f)); }
        else if (code < 0x10000)
        { out += char(0xe0 | code >> 12); out += char(0x80 | (code >> 6 & 0x3f)); out += char(0x80 | (code & 0x3f)); }
        else
        {
            out += char(0xf0 | code >> 18); out += char(0x80 | (code >> 12 & 0x3f));
            out += char(0x80 | (code >> 6 & 0x3f)); out += char(0x80 | (code & 0x3f));
        }
    }
    return out;
}

class Clipboard
{
    std::mutex lock;
    std::u16string text;              // be_clipboard's, for Windows
    std::vector<std::string> files;   // host paths
    unsigned kinds = 0;
    bool pending = false;             // kinds to offer on the next Pump
    std::atomic<int64> written{-1};   // be_clipboard's count after our own write
    unsigned generation = 0;          // of the guest's content taken last
    X86::HostClipboard::Provider provider = {};

    static bool Text(void *context, uint16_t **units, unsigned *count)
    {
        auto &clipboard = *static_cast<Clipboard *>(context);
        std::lock_guard<std::mutex> hold(clipboard.lock);
        if (!(clipboard.kinds & X86::HostClipboard::Text)) return false;
        *count = unsigned(clipboard.text.size());
        *units = static_cast<uint16_t *>(malloc((*count + 1) * 2));
        if (!*units) return false;
        memcpy(*units, clipboard.text.data(), *count * 2);
        (*units)[*count] = 0;
        return true;
    }
    static bool Files(void *context, char **list, unsigned *bytes)
    {
        auto &clipboard = *static_cast<Clipboard *>(context);
        std::vector<std::string> paths;
        {
            std::lock_guard<std::mutex> hold(clipboard.lock);
            paths = clipboard.files;
        }
        std::string out;
        for (const auto &path : paths)
            if (std::string guest; clipboard.to_guest && clipboard.to_guest(path, guest)) { out += guest; out += '\0'; }
        if (out.empty()) return false;
        out += '\0';
        *bytes = unsigned(out.size());
        *list = static_cast<char *>(malloc(out.size()));
        if (!*list) return false;
        memcpy(*list, out.data(), out.size());
        return true;
    }

  public:
    // A host file as a guest path (a drive may be mounted for it), and back.
    std::function<bool(const std::string &, std::string &)> to_guest, to_host;

    void Install()
    {
        provider.context = this;
        provider.Text = Text;
        provider.Files = Files;
        X86::HostClipboard::SetProvider(&provider);
        generation = X86::HostClipboard::Guest().generation;
        Changed();
    }
    void Remove() { X86::HostClipboard::SetProvider(nullptr); }
    // be_clipboard changed (B_CLIPBOARD_CHANGED, on the window's thread).
    void Changed()
    {
        if (!be_clipboard->Lock()) return;
        std::u16string new_text;
        std::vector<std::string> new_files;
        const bool own = be_clipboard->SystemCount() == written;
        if (BMessage *data = be_clipboard->Data(); data && !own)
        {
            const char *bytes = nullptr;
            ssize_t size = 0;
            if (data->FindData("text/plain", B_MIME_TYPE, (const void **)&bytes, &size) == B_OK)
                new_text = ToGuestText(bytes, size_t(size));
            entry_ref ref;
            for (int32 i = 0; data->FindRef("refs", i, &ref) == B_OK; ++i)
                if (BPath path(&ref); path.InitCheck() == B_OK) new_files.emplace_back(path.Path());
        }
        be_clipboard->Unlock();
        if (own) return;
        std::lock_guard<std::mutex> hold(lock);
        text = std::move(new_text);
        files = std::move(new_files);
        kinds = (text.empty() ? 0 : X86::HostClipboard::Text) | (files.empty() ? 0 : X86::HostClipboard::Files);
        pending = true;
    }
    // The machine's thread, between two turns of the guest.
    void Pump()
    {
        {
            std::lock_guard<std::mutex> hold(lock);
            if (pending && kinds) X86::HostClipboard::Offer(kinds);
            pending = false;
        }
        const auto &content = X86::HostClipboard::Guest();
        if (content.generation == generation) return;
        generation = content.generation;
        if (!content.text && !content.files) return;
        if (!be_clipboard->Lock()) return;
        be_clipboard->Clear();
        BMessage *data = be_clipboard->Data();
        if (content.text)
        {
            const std::string utf8 = ToHostText(content.text, content.text_units);
            data->AddData("text/plain", B_MIME_TYPE, utf8.data(), ssize_t(utf8.size()));
        }
        for (size_t at = 0; content.files && to_host && at < content.files_bytes;)
        {
            const char *name = content.files + at;
            const size_t length = strnlen(name, content.files_bytes - at);
            if (!length || length == content.files_bytes - at) break;
            entry_ref ref;
            if (std::string host; to_host(std::string(name, length), host) && get_ref_for_path(host.c_str(), &ref) == B_OK)
                data->AddRef("refs", &ref);
            at += length + 1;
        }
        be_clipboard->Commit();
        written = be_clipboard->SystemCount();
        be_clipboard->Unlock();
    }
};
} // namespace HostClipboardRenku
