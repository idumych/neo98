#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build neo98-host for VitruvianOS (V\\OS) x86_64: the native BeAPI host of
Renku OS (tools/neo98_renku.cpp) over the Linux kernel paths of the runtime.

V\\OS is a BeOS-like OS based on Linux: the BeAPI on a Linux kernel, with a
Debian trixie userland. So the window, menus, seamless mode, clipboard,
settings and sound are Renku's (tools/*_renku.*), compiled against V\\OS's
BeAPI with -DNEO98_VOS, and everything that talks to the kernel or the file
system is Linux's: the direct engine of tools/host_native_cpu.cpp with
tools/direct_bridge.S (modify_ldt, syscall user dispatch, PR_SET_TSC,
ARCH_SET_CPUID), /proc, ext4. Only the host's own source sees V\\OS's
headers; the runtime is compiled as on Linux.

Source V\\OS's link-time SDK first (tools/vos-sdk/make-sdk.sh), or build on
V\\OS itself with vos-dev installed:

    . .vos-sdk/sdk/env.sh
    python3 tools/vos_app.py        # build/vos/neo98-host and libdosbox-pure.so

Needs GCC, python3, glslangValidator and the Vulkan and X11 headers
(Debian: build-essential glslang-tools libvulkan-dev libx11-dev); the X11
headers only for the types of the Linux renderer, which V\\OS never asks for
an X11 surface (tools/host_vulkan_renku.h). No Unicorn: the direct engine.
Saved states are left out, as on Renku (tools/renku_app.py).
"""
import os
from pathlib import Path
import shlex
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import renku_app
from native_app import ROOT, sources, arm64_table, export_contract_assets

OUT = ROOT / 'build/vos'
renku_app.OUT = OUT  # compile_objects, link and dos_core write under build/vos
os.environ.setdefault('CXX', 'g++')
# The runtime needs nothing of V\OS: the BeAPI flags go to the host's source only.
os.environ['HAIKU_CROSS_CFLAGS'] = '-pipe'  # renku_app.toolchain wants it set
os.environ['HAIKU_CROSS_LDFLAGS'] = os.environ.get('LDFLAGS') or '-pipe'
DIRECT = ['-DNEO98_NO_UNICORN']
FLAGS = [*renku_app.FLAGS, *DIRECT, *shlex.split(os.environ.get('CXXFLAGS', ''))]  # a packager's flags last


def vos_flags():
    """The BeAPI's compile and link flags: pkg-config vos (the SDK's env.sh
    points PKG_CONFIG_PATH at its vos.pc), and NEO98_VOS for the host."""
    try:
        cflags = subprocess.check_output(['pkg-config', '--cflags', 'vos'], text=True).split()
        libs = subprocess.check_output(['pkg-config', '--libs', 'vos'], text=True).split()
    except (OSError, subprocess.CalledProcessError):
        raise SystemExit('pkg-config vos failed: source the V\\OS SDK (. .vos-sdk/sdk/env.sh) or install vos-dev')
    private = os.environ.get('VOS_PRIVATE', '/system/develop/headers/private')
    # BAboutWindow's header is a private one on V\OS (vitruvianos.md).
    return [*cflags, '-I', f'{private}/interface', '-DNEO98_VOS', '-Wno-multichar'], libs


def runtime_objects():
    """The runtime as the Linux x64 hosts link it: the direct engine with its
    Linux bridge, no Unicorn, the registry from the hives of drive C:."""
    export_contract_assets()
    arm64_table()
    names = [s for s in sources if s not in ('registry', 'x86_cpu_unicorn')]
    objects = renku_app.compile_objects([(ROOT / 'src/fiber_x86_64.S', 'fiber_x86_64.S')] +
                                        [(ROOT / 'src' / f'{s}.cpp', s) for s in names], FLAGS)
    objects += renku_app.compile_objects([(ROOT / 'src/registry.cpp', 'registry')], [*FLAGS, '-DNEO98_NO_REGISTRY_IMAGE'])
    objects += renku_app.compile_objects([(ROOT / 'tools/host_native_cpu.cpp', 'host_native_cpu'),
                                          (ROOT / 'tools/direct_bridge.S', 'direct_bridge.S')], FLAGS)
    return objects


def vulkan_objects(flags):
    """The Linux renderer and its shader translator (tools/host_vulkan.cpp),
    with Debian's Vulkan headers; it reads the picture back on V\\OS."""
    from build_vulkan_shaders import generate
    generate()
    return renku_app.compile_objects([(ROOT / 'tools/host_vulkan.cpp', 'host_vulkan'), (ROOT / 'tools/vulkan_program.cpp', 'vulkan_program'),
                                      (ROOT / 'src/d3d_shader_msl.cpp', 'd3d_shader_msl')], flags)


def build_host():
    from build_dosbox_pure import state_identity
    beapi, beapi_libs = vos_flags()
    vulkan = os.environ.get('NEO98_WITH_VULKAN', '1') == '1'
    flags = [*FLAGS, '-DNEO98_WITH_DOSBOX', *(['-DNEO98_WITH_VULKAN'] if vulkan else [])]
    if os.environ.get('NEO98_VERSION'):  # packaging/vos/build-deb.sh: the version About shows
        beapi.append(f'-DNEO98_VERSION="{os.environ["NEO98_VERSION"]}"')
    core = renku_app.dos_core()
    objects = renku_app.compile_objects([(ROOT / 'tools/neo98_renku.cpp', 'neo98_vos')], [*flags, *beapi])
    objects += renku_app.compile_objects([(ROOT / 'tools/host_dos_vm.cpp', 'host_dos_vm')],
                                         [*flags, '-DNEO98_VOS', f'-DNEO98_DOSBOX_CORE="{core.name}"',
                                          f'-DNEO98_DOS_CORE_ID="{state_identity()}"'])
    libraries = [*beapi_libs, '-lmedia', '-ltracker', '-ldl', '-pthread', '-lz']
    if vulkan:
        objects += vulkan_objects(flags)
        libraries.append('-lvulkan')
    return renku_app.link('neo98-host', [*objects, *runtime_objects()], libraries)


def main():
    if sys.argv[1:]:
        raise SystemExit('usage: python3 tools/vos_app.py')
    build_host()
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
