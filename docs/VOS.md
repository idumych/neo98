# Neo98 on VitruvianOS

This branch of the fork runs Neo98 on [VitruvianOS](https://github.com/VitruvianOS/Vitruvian)
(V\OS) 0.7, x86_64 and arm64, a BeOS-like OS based on Linux: the BeAPI on a Linux kernel, with
a Debian trixie userland. Neo98's window is the native BeAPI host of the [Renku OS port](RENKU.md):
a BWindow with its own menu bar, Deskbar entries in seamless mode, the BeOS clipboard,
settings in `~/config/settings/Neo98` and sound through the Media Kit. Underneath, on x86_64
Windows code runs directly on the processor through the Linux kernel, as in Neo98 for Linux; on
arm64 [FEX](https://github.com/FEX-Emu/FEX) translates it to ARM code, as in Neo98 for the
Mac. Either way V\OS needs no kernel changes.

## Installing

```sh
sudo apt install ./neo98_0.2.37.2-1_amd64.deb     # a PC (x86_64)
sudo apt install ./neo98_0.2.37.2-1_arm64.deb     # an ARM64 computer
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

## ARM64

On arm64, FEXCore, the translator of Neo98 for the Mac, runs the programs' x86 code: it
translates each block of code to ARM64 the first time it runs and keeps the translation. FEX
comes from Linux, so on V\OS it is built as FEX itself is, with Neo98's patches
(`fex/patches`, `tools/build_fex_host.py`); only Neo98's glue (`tools/host_fex_cpu.cpp`) has
a few Linux spots: the processor's features from the kernel, mapping memory twice with
`mremap`, and the Linux signal context. As on the Mac, 16-bit code (Windows 3.x programs, the
16-bit halves of Windows 98's own DLLs) runs on Unicorn beside it, so the arm64 package
carries `libunicorn.so.2` in `/usr/lib/neo98`.

The arm64 package was tested in QEMU's emulated arm64 machine, not on ARM64 hardware (see
Tested): there it reached the Windows desktop about 35 seconds after starting, and the first
start of a fresh drive C:, which runs Windows' first-start programs, took about 9 minutes. Real
hardware should be much faster, but how fast hasn't been measured.

## Tested

Neo98 0.2.37.2 was tested on VitruvianOS 0.7.0 (Debian trixie, Linux 6.12), with the release
packages:

- **arm64, on emulated arm64** (QEMU's `virt` machine with a Cortex-A72, no ARM64 hardware): the
  .deb installs with apt, Neo98 is in Deskbar's Applications menu, the setup assistant takes a
  copied Windows 98 SE drive C: and starts it, Windows reaches its desktop with its 32-bit
  programs on FEX (the log says `CPU engine=fex`; Unicorn only for 16-bit code), the menus, the
  MS-DOS Prompt, sound (the Welcome music, captured from the VM's sound card), the clipboard
  both ways, and Quit.
- **x86_64** in QEMU/KVM: install, the desktop on the direct engine (`CPU engine=native`) and
  sound, as a quick check of the same build; 0.2.37.1 had the full test (seamless mode,
  settings, opening an `.exe` from Tracker, About), and the x86_64 code is unchanged.

A CD image install was checked only up to the assistant's first step in 0.2.37.1.

## Known issues

- **Switching seamless mode on while Windows runs** (View > Seamless): clicks on the windows
  that were open can land in the wrong place, so menus and dialogs seem not to open; in the last
  test they still did more than a minute later. The keyboard works. Once, Neo98 crashed as a dialog opened in that state. Starting in seamless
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
| arm64 | not built | FEX for 32-bit code, Unicorn for 16-bit code |
| Vulkan picture | straight into the window (`VK_RENKU_surface`) | read back into the window |
| File types of Windows | added by the package (`setmime`) | added by the app at its start, in your MIME database |
| Setup tools | HaikuPorts (`pkgman`) | Debian (`apt`) |

## Building

The release packages are built by `.github/workflows/deb.yml` in a Debian trixie container,
natively on GitHub's x86_64 and arm64 machines, against V\OS's link-time SDK:

```sh
sudo apt install build-essential clang llvm lld python3 git curl glslang-tools libvulkan-dev libx11-dev zlib1g-dev attr
sudo apt install cmake ninja-build bison flex libfl-dev patch   # arm64 only: FEXCore, Unicorn, V\OS's rc
sh tools/vos-sdk/make-sdk.sh .vos-sdk     # V\OS's headers and libraries, from repo.v-os.dev
. .vos-sdk/sdk/env.sh
python3 tools/vos_app.py                  # build/vos/neo98-host, libdosbox-pure.so (arm64: libunicorn.so.2)
sh packaging/vos/build-deb.sh             # neo98_<version>-<revision>_<amd64|arm64>.deb
```

The host is `tools/neo98_renku.cpp` compiled with `-DNEO98_VOS`. The V\OS differences are
small `NEO98_VOS` branches in the Renku host files and `tools/host_file_types_vos.h`;
everything that talks to the kernel or the file system takes Neo98's Linux code. On arm64,
`tools/vos_app.py` links FEXCore (`tools/build_fex_host.py`, Debian's clang) and Unicorn
(`tools/build_unicorn_host.py`) instead of the direct engine, and compiles with
`-fsigned-char`, as plain `char` is on x86-64 and on Apple's arm64.
