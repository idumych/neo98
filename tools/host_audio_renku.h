// SPDX-License-Identifier: GPL-2.0-or-later
// The sound of the Renku OS host: a BSoundPlayer of the Media Kit pulls frames
// out of the mixer of src/sound.h, as tools/host_audio.h does through SDL on
// Linux. BSoundPlayer, not SDL, because SDL's Haiku driver starts a
// BApplication of its own, and this host already is one. The player runs at
// the mixer's one output format (44.100 frames a second, 16-bit stereo); a
// lock of its own keeps Render out of the mixer while a guest thread changes
// a source, as SDL_LockAudioDevice does on Linux.
// shortcut: no microphone yet (Sound::Input stays unset; Windows sees none).
#pragma once
#include "../src/sound.h"
// ByteOrder.h before SoundPlayer.h: VitruvianOS's media2/MediaDefs.h picks
// B_MEDIA_HOST_ENDIAN with #if B_HOST_IS_LENDIAN but doesn't include the
// header that defines it, so without it the samples were sent as big-endian
// and V\OS byte-swapped every one into full-scale noise.
#include <ByteOrder.h>
#include <Locker.h>
#include <SoundPlayer.h>
#include <cstdio>
#include <memory>

namespace HostAudio
{
class Device
{
  public:
    void Install()
    {
        Sound::Output output;
        output.owner = this;
        output.Start = [](void *owner) { return ((Device *)owner)->Start(); };
        output.Stop = [](void *owner) { ((Device *)owner)->Stop(); };
        output.Lock = [](void *owner) { ((Device *)owner)->lock.Lock(); };
        output.Unlock = [](void *owner) { ((Device *)owner)->lock.Unlock(); };
        output.block = BlockFrames;
        Sound::SetOutput(output);
    }
    // Before the application ends: the player's node thread fills buffers
    // from the Media Kit's shared buffer list, which goes with the roster.
    void Stop()
    {
        if (!player) return;
        player->Stop();
        player.reset();
    }

  private:
    // As on Linux: 1024 frames, 23 milliseconds, the step of a DirectSound
    // play cursor (src/x86_dsound_vxd.cpp).
    static constexpr unsigned BlockFrames = 1024;
    std::unique_ptr<BSoundPlayer> player;
    bool told = false;          // the player's format, once in the log
    BLocker lock{"neo98 sound"};
    bool refused = false;

    bool Start()
    {
        if (player) return true;
        if (refused) return false;
        media_raw_audio_format format = media_raw_audio_format::wildcard;
        format.frame_rate = Sound::OutputRate;
        format.channel_count = Sound::OutputChannels;
        format.format = media_raw_audio_format::B_AUDIO_SHORT;
        format.byte_order = B_MEDIA_HOST_ENDIAN;
        format.buffer_size = BlockFrames * 2 * Sound::OutputChannels;
        player = std::make_unique<BSoundPlayer>(&format, "Neo98", [](void *self, void *buffer, size_t bytes,
                                                                     const media_raw_audio_format &given) {
            auto &device = *(Device *)self;
            device.lock.Lock();
            if (!device.told)
            {
                device.told = true;
                fprintf(stderr, "Neo98: sound output %.0f Hz, %u channels, format 0x%x, byte order %u\n",
                        given.frame_rate, unsigned(given.channel_count), unsigned(given.format),
                        unsigned(given.byte_order));
            }
            Sound::Shared().Render((short *)buffer, unsigned(bytes / (2 * Sound::OutputChannels)));
            device.lock.Unlock();
        }, nullptr, this);
        if (player->InitCheck() != B_OK || player->Start() != B_OK)
        {
            fprintf(stderr, "Neo98: no sound output (the media server answered %s)\n", strerror(player->InitCheck()));
            player.reset();
            refused = true;
            return false;
        }
        player->SetHasData(true);
        return true;
    }
};
} // namespace HostAudio
