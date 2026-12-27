# Neo98 on Renku OS

This branch ports Neo98 to [Renku OS](https://github.com/RenkuOS/Source) x86_64, a fork of
Haiku. The window and menus are native BeAPI, not GTK, and Windows code runs directly on the
processor, as on Linux x64. It's a work in progress, and it's been tested only in KVM
virtual machines.

![The Windows 98 desktop in Neo98's native Renku window, with its menu bar](images/renku-desktop.png)

## What works

| | State |
|---|---|
| Windows 98 SE desktop, Explorer, Start menu | works, in a native window with its own menu bar |
| 32-bit programs (Notepad, Paint, WordPad, Calculator, Media Player) | work |
| 16-bit programs (File Manager, WINVER, SysEdit) | work |
| MS-DOS Prompt and DOS programs (EDIT) | work, through Neo98's DOSBox Pure core built for Renku |
| Seamless mode (`--seamless`, View > Seamless) | works: each Windows window is a Renku window with a Deskbar entry |
| Game machines (File > Open as game machine…) | work |
| Sound | works, through the Media Kit |
| Clipboard | text both ways; pictures from Windows to Renku only |
| Drag and drop from Tracker, Renku folders as drives, settings | work |
| Setup assistant with an existing Windows 98 folder | works |
| Installing Windows 98 from an ISO on Renku | not yet: needs Python 3, QEMU, mtools, cabextract and tesseract from HaikuPorts |
| Vulkan and 3D | not ported yet. Renku has Vulkan: Mesa 26's lavapipe with `VK_RENKU_surface` (RenkuOSPorts), and GPU drivers for PowerVR, V3D and Intel Gen9 in progress |
| Package | `neo98-<version>-1-x86_64.hpkg`, with an icon and the Windows file types |

| | |
|---|---|
| ![The setup assistant](images/renku-setup.png) | ![Notepad and Calculator as separate Renku windows in seamless mode](images/renku-seamless.png) |
| ![EDIT in an MS-DOS Prompt window](images/renku-dos.png) | ![The game machines window](images/renku-game-machines.png) |
| ![Paint in Neo98 on Renku](images/renku-paint.png) | ![Neo98 in Deskbar's Applications menu](images/renku-deskbar.png) |

## What it needs from the Renku kernel

Running Windows code directly needs kernel features that are still open pull requests in
RenkuOS/Source:
- 16- and 32-bit code segments in the LDT (#2259, #2251);
- 16-bit stack segments (#2252);
- syscall user dispatch (#2253);
- RDTSC and CPUID traps (#2254);
- mappings from 64 KB (#2255);
- the right fault address (#2256);
- timers, signal order and zero-size mappings (#2263–#2265);
- a free low 4 GB (#2266).

Without them, build with `NEO98_RENKU_CPU` unset: Unicorn runs the code instead, more slowly.

## Building

Cross-built on Linux with Renku's cross toolchain:

```sh
. /path/to/renku/toolchain/env.sh
NEO98_RENKU_CPU=direct python3 tools/renku_app.py --host   # build/renku/neo98-host and the DOS core
sh packaging/renku/build-hpkg.sh                           # the .hpkg
```

The Renku code sits in `tools/*_renku.*`, `tools/renku_*` and `packaging/renku/`, and behind
`__HAIKU__`. The Linux and macOS builds are unchanged.
