# Neo98 on VitruvianOS

This branch of the fork runs Neo98 on [VitruvianOS](https://github.com/VitruvianOS/Vitruvian)
(V\OS) 0.7 x86_64, a BeOS-like OS based on Linux: the BeAPI on a Linux kernel, with a Debian
trixie userland. Neo98's window is the native BeAPI host of the [Renku OS port](RENKU.md):
a BWindow with its own menu bar, Deskbar entries in seamless mode, the BeOS clipboard,
settings in `~/config/settings/Neo98` and sound through the Media Kit. Underneath, Windows
code runs directly on the processor through the Linux kernel, as in Neo98 for Linux, so V\OS
needs no kernel changes.

## Installing

```sh
sudo apt install ./neo98_0.2.37.1-1_amd64.deb
```

Neo98 then appears in Deskbar's Applications menu. The first start shows the setup assistant.
Choose the folder of a Windows 98 SE that Neo98 set up (on Linux, a Mac or Renku OS), or a
Windows 98 SE CD image to install from. The package holds no Windows files.

Installing from a CD image runs Windows Setup in QEMU and needs a few Debian packages that the
.deb only suggests:

```sh
sudo apt install python3 qemu-system-x86 mtools cabextract tesseract-ocr 7zip
```

3D (Direct3D, OpenGL, Glide) goes through Vulkan; the .deb recommends `mesa-vulkan-drivers`
(lavapipe, or your GPU's driver) and `libshaderc1` for Direct3D's shaders.

## Only x86_64

There is no arm64 package. Neo98 runs the programs' x86 code directly on an x86-64 processor;
its translator for ARM processors (FEX) exists only for macOS, and the portable Unicorn engine
would be far too slow.

## Tested

Neo98 0.2.37.1 was tested on VitruvianOS 0.7.0 (Debian trixie, Linux 6.12) x86_64 in QEMU/KVM:
the .deb installs with apt, Neo98 is in Deskbar's Applications menu, the setup assistant takes a
copied Windows 98 SE drive C: and starts it, Windows runs on the direct engine (the log says
`CPU engine=native`), the MS-DOS Prompt, the menus, the clipboard both ways, seamless mode
(started in it, switched off, and quitting by itself when the last Windows window closes),
settings that outlive a restart, opening an `.exe` from Tracker, About, and Quit. A CD image install was checked only up to the
assistant's first step (it runs the setup script, which checks the image).

## Known issues

- **Sound is noise.** Every Windows sound comes out as loud noise on V\OS, although the Media
  Kit player reports 16-bit stereo at 44.1 kHz and plays a test tone cleanly. Turn the volume
  down until this is fixed.
- **Switching seamless mode on while Windows runs** (View > Seamless): for up to a minute,
  until Windows takes the new screen size, clicks land in the wrong place, so menus and dialogs
  seem not to open. Once, Neo98 crashed as a dialog opened in that state. Starting in seamless
  mode (Neo98 remembers it) and switching it off work.
- V\OS identifies a file by its contents before its extension: `.exe` files get Neo98's type
  through a rule for their `MZ` header, but `.bat` and `.cue` files stay plain text, and `.com`
  files without a header aren't recognised. Open those with **File > Open program…**.
- A folder that Neo98 uses as a drive (such as the folder of a program you open from Tracker)
  gets two small files, `.neo98-volume` and `.neo98-index`, with the drive's label and the
  Windows file names. Linux file managers hide them; Tracker shows them.

## Differences from Renku OS

| | Renku OS | VitruvianOS |
|---|---|---|
| Direct engine | Renku kernel calls (`__HAIKU__`, open pull requests) | the Linux kernel's: `modify_ldt`, syscall user dispatch, `PR_SET_TSC`, `ARCH_SET_CPUID` |
| Vulkan picture | straight into the window (`VK_RENKU_surface`) | read back into the window |
| File types of Windows | added by the package (`setmime`) | added by the app at its start, in your MIME database |
| Setup tools | HaikuPorts (`pkgman`) | Debian (`apt`) |

## Building

The release package is built by `.github/workflows/deb.yml` in a Debian trixie container,
against V\OS's link-time SDK:

```sh
sudo apt install build-essential clang llvm lld python3 git curl glslang-tools libvulkan-dev libx11-dev zlib1g-dev attr
sh tools/vos-sdk/make-sdk.sh .vos-sdk     # V\OS's headers and libraries, from repo.v-os.dev
. .vos-sdk/sdk/env.sh
python3 tools/vos_app.py                  # build/vos/neo98-host and libdosbox-pure.so
sh packaging/vos/build-deb.sh             # neo98_<version>-1_amd64.deb
```

The host is `tools/neo98_renku.cpp` compiled with `-DNEO98_VOS`. The V\OS differences are
small `NEO98_VOS` branches in the Renku host files and `tools/host_file_types_vos.h`;
everything that talks to the kernel or the file system takes Neo98's Linux code.
