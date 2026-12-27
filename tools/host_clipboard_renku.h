// SPDX-License-Identifier: GPL-2.0-or-later
// The clipboard of Renku OS (be_clipboard) for the clipboard of the guest,
// src/host_clipboard.h, in the place of tools/host_clipboard_gtk_linux.h.
// Text travels as "text/plain" in UTF-8, files as "refs", pictures as an
// archived BBitmap under "image/bitmap" (as ShowImage and WonderBrush copy
// them) and as CF_DIB in Windows. The window's
// thread hears that be_clipboard changed (B_CLIPBOARD_CHANGED) and reads it
// into a copy; the machine's thread offers that copy to Windows and puts
// what a Windows program copied on be_clipboard, between two turns of the
// guest, as the Linux host does from its loop.
// shortcut: a picture only as "image/bitmap"; image files' own types
// (image/png data) are not read.
#pragma once
#include "../src/host_clipboard.h"
#include <Bitmap.h>
#include <Clipboard.h>
#include <Entry.h>
#include <Path.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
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

inline unsigned Little(const unsigned char *bytes, unsigned count)
{
    unsigned value = 0;
    for (unsigned i = 0; i < count; ++i) value |= unsigned(bytes[i]) << (i * 8);
    return value;
}
// A packed DIB of Windows (CF_DIB) as a B_RGB32 bitmap; nullptr for one it
// cannot read. The checks and depths of LinuxHost::ClipboardPixbuf
// (tools/linux_clipboard_image.h), which writes a GdkPixbuf.
inline BBitmap *DibToBitmap(const unsigned char *dib, size_t bytes)
{
    if (!dib || bytes < 40) return nullptr;
    const unsigned header = Little(dib, 4), bits = Little(dib + 14, 2), compression = Little(dib + 16, 4);
    const int width = int(Little(dib + 4, 4)), signed_height = int(Little(dib + 8, 4));
    if (signed_height == INT32_MIN) return nullptr;
    const int height = signed_height < 0 ? -signed_height : signed_height;
    if (header < 40 || header > bytes || width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        uint64_t(width) * height > (64u << 20))
        return nullptr;
    if (compression != 0 && !(compression == 3 && (bits == 16 || bits == 32))) return nullptr;
    if (bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) return nullptr;
    unsigned colours = bits <= 8 ? Little(dib + 32, 4) : 0;
    if (bits <= 8 && (!colours || colours > (1u << bits))) colours = 1u << bits;
    unsigned masks[3] = {0x7c00, 0x3e0, 0x1f};
    if (bits == 32) { masks[0] = 0xff0000; masks[1] = 0xff00; masks[2] = 0xff; }
    size_t at = header;
    if (compression == 3)
    {
        if (bytes < 52) return nullptr;
        for (unsigned i = 0; i < 3; ++i) masks[i] = Little(dib + 40 + i * 4, 4);
        if (header == 40) at += 12;
    }
    const size_t palette = at;
    at += size_t(colours) * 4;
    const size_t stride = (size_t(width) * bits + 31) / 32 * 4;
    if (at > bytes || stride * height > bytes - at) return nullptr;
    auto *bitmap = new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGB32);
    if (bitmap->InitCheck() != B_OK) { delete bitmap; return nullptr; }
    const auto channel = [](unsigned pixel, unsigned mask) -> uint8 {
        if (!mask) return 0;
        const unsigned shift = unsigned(__builtin_ctz(mask)), maximum = mask >> shift;
        return uint8(uint64_t((pixel & mask) >> shift) * 255 / maximum);
    };
    for (int y = 0; y < height; ++y)
    {
        const unsigned char *row = dib + at + stride * (signed_height < 0 ? y : height - 1 - y);
        auto *out = static_cast<uint8 *>(bitmap->Bits()) + size_t(y) * bitmap->BytesPerRow();
        for (int x = 0; x < width; ++x, out += 4)
        {
            // B_RGB32 is blue, green, red, then a byte that is not read.
            out[3] = 255;
            if (bits <= 8)
            {
                unsigned index = bits == 8 ? row[x] : bits == 4 ? (row[x / 2] >> (x & 1 ? 0 : 4)) & 15
                                                                : (row[x / 8] >> (7 - (x & 7))) & 1;
                if (index >= colours) index = 0;
                memcpy(out, dib + palette + index * 4, 3);
            }
            else if (bits == 24) memcpy(out, row + x * 3, 3);
            else
            {
                const unsigned pixel = Little(row + x * (bits / 8), bits / 8);
                for (unsigned i = 0; i < 3; ++i) out[2 - i] = channel(pixel, masks[i]);
            }
        }
    }
    return bitmap;
}
// A bitmap of Renku as a 24-bit packed DIB, a transparent pixel on white,
// as LinuxHost::ClipboardDib does.
inline bool BitmapToDib(const BBitmap &source, std::vector<unsigned char> &dib)
{
    const BRect bounds = source.Bounds();
    const int width = bounds.IntegerWidth() + 1, height = bounds.IntegerHeight() + 1;
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 || uint64_t(width) * height > (64u << 20))
        return false;
    // Any colour space as B_RGBA32 first: blue, green, red, alpha.
    BBitmap rgba(BRect(0, 0, width - 1, height - 1), B_RGBA32);
    if (rgba.InitCheck() != B_OK) return false;
    const bool alpha = source.ColorSpace() == B_RGBA32 || source.ColorSpace() == B_RGBA15;
    if (source.ColorSpace() == B_RGBA32 || source.ColorSpace() == B_RGB32)
        for (int y = 0; y < height; ++y)
            memcpy(static_cast<uint8 *>(rgba.Bits()) + size_t(y) * rgba.BytesPerRow(),
                   static_cast<const uint8 *>(source.Bits()) + size_t(y) * source.BytesPerRow(), size_t(width) * 4);
    else if (rgba.ImportBits(&source) != B_OK) return false;
    const size_t stride = (size_t(width) * 3 + 3) & ~size_t(3);
    dib.assign(40 + stride * height, 0);
    const auto put = [&](unsigned offset, unsigned value, unsigned count) {
        for (unsigned i = 0; i < count; ++i) dib[offset + i] = uint8(value >> (i * 8));
    };
    put(0, 40, 4);
    put(4, unsigned(width), 4);
    put(8, unsigned(height), 4);
    put(12, 1, 2);
    put(14, 24, 2);
    put(20, unsigned(stride * height), 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
        {
            const uint8 *pixel = static_cast<const uint8 *>(rgba.Bits()) + size_t(y) * rgba.BytesPerRow() + x * 4;
            uint8 *out = dib.data() + 40 + stride * (height - 1 - y) + size_t(x) * 3;
            const unsigned a = alpha ? pixel[3] : 255;
            for (unsigned i = 0; i < 3; ++i) out[i] = uint8((unsigned(pixel[i]) * a + 255 * (255 - a) + 127) / 255);
        }
    return true;
}

class Clipboard
{
    std::mutex lock;
    std::u16string text;              // be_clipboard's, for Windows
    std::vector<std::string> files;   // host paths
    std::vector<unsigned char> image; // be_clipboard's picture as CF_DIB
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

    static bool Image(void *context, unsigned char **dib, unsigned *bytes)
    {
        auto &clipboard = *static_cast<Clipboard *>(context);
        std::lock_guard<std::mutex> hold(clipboard.lock);
        if (clipboard.image.empty()) return false;
        *bytes = unsigned(clipboard.image.size());
        *dib = static_cast<unsigned char *>(malloc(clipboard.image.size()));
        if (!*dib) return false;
        memcpy(*dib, clipboard.image.data(), clipboard.image.size());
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
        provider.Image = Image;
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
        std::vector<unsigned char> new_image;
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
            if (BMessage archive; data->FindMessage("image/bitmap", &archive) == B_OK)
                if (BBitmap picture(&archive); picture.InitCheck() == B_OK) BitmapToDib(picture, new_image);
        }
        be_clipboard->Unlock();
        if (own) return;
        std::lock_guard<std::mutex> hold(lock);
        text = std::move(new_text);
        files = std::move(new_files);
        image = std::move(new_image);
        kinds = (text.empty() ? 0 : X86::HostClipboard::Text) | (files.empty() ? 0 : X86::HostClipboard::Files) |
                (image.empty() ? 0 : X86::HostClipboard::Image);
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
        if (!content.text && !content.files && !content.image) return;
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
        if (content.image)
            if (std::unique_ptr<BBitmap> picture(DibToBitmap(content.image, content.image_bytes)); picture)
                if (BMessage archive; picture->Archive(&archive) == B_OK) data->AddMessage("image/bitmap", &archive);
        be_clipboard->Commit();
        written = be_clipboard->SystemCount();
        be_clipboard->Unlock();
    }
};
} // namespace HostClipboardRenku
