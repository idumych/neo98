#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build neo98-cli, neo98-host and the self-contained tests for Renku OS x86_64, cross-compiled on Linux.

Renku OS is a fork of Haiku. Source the Renku cross toolchain first; its env.sh
sets CXX, HAIKU_CROSS_CFLAGS and HAIKU_CROSS_LDFLAGS and puts Haiku's `package`
tool on PATH:

    . /path/to/tc/env.sh
    python3 tools/renku_app.py                 # build/renku/neo98-cli
    python3 tools/renku_app.py test_fiber ...  # tools/<name>.cpp as well
    python3 tools/renku_app.py --host          # build/renku/neo98-host, the BeAPI host,
                                               # and libdosbox-pure.so, its DOS machine
    python3 tools/renku_app.py --tests         # every test of TESTS and run-tests.sh

The runtime is the `sources` list of tools/native_app.py, compiled as the Linux
hosts compile it (FAST_FLAGS, NEO98_RUNTIME_CONTENT, the registry without its
image), with GCC, Renku's own compiler. The x86 engine is Unicorn, from
HaikuPorts' package; NEO98_RENKU_CPU=direct links the direct engine of
tools/host_native_cpu.cpp instead, as on Linux x64. Unicorn is GPL-2.0-only.

Saved states are left out: their table comes from the clang/DWARF tooling of
tools/state_layout.py, so this build keeps no Windows states.
"""
import hashlib
import os
from pathlib import Path
import shlex
import subprocess
import sys
import urllib.request
from concurrent.futures import ThreadPoolExecutor

from native_app import ROOT, FAST_FLAGS, sources, arm64_table, export_contract_assets

OUT = ROOT / 'build/renku'
DEPS = ROOT / 'build/renku-deps'
HAIKUPORTS = 'https://haikuports-repository.cdn.haiku-os.org/master/x86_64/current/packages/'
# Libraries the runtime links that Renku's base system does not carry the
# headers or link files of: (package file, sha256). libiconv itself is part of
# every Renku install; its devel package gives iconv.h.
PACKAGES = {
    'unicorn': ('unicorn-2.1.2-1-x86_64.hpkg', 'e15782bc448e083c3186b94d1a08860f0eeff4ff74e7aa25868e0b75bebd85f2'),
    'libiconv': ('libiconv-1.19.1-1-x86_64.hpkg', 'fa6d2579698403dd28d334df4665b490a0e1af63239cb0e499ac82b7eb789b4c'),
    'libiconv_devel': ('libiconv_devel-1.19.1-1-x86_64.hpkg', 'e1e4ffce46e23b04bf2c1645da3907203152ab3b0d585814dd2a9afc4351569e'),
    # Vulkan (direct builds only): headers, and libvulkan.so.1 to link against.
    # At run time the 3D needs a loader and a driver with VK_RENKU_surface for
    # the picture (RenkuOSPorts' vulkan_loader and mesa_lavapipe); without the
    # surface it still renders, and reads the picture back.
    'vulkan_headers': ('vulkan_headers-1.4.367-1-any.hpkg', '25a00972b4efb7f64bb35cd3f24ab17fdd4fa3be329b29f983a5a168a402b860'),
    'vulkan_loader': ('vulkan_loader-1.4.367-1-x86_64.hpkg', '99cf3507de32353752a2afad5b8a4cc23319eac028c7ee39867baeb7d4233df1'),
}
# GCC, unlike the clang of the other builds: -std=c++17 hides the BSD and GNU
# parts of Haiku's headers that clang on glibc shows (getifaddrs,
# cfsetspeed), and GCC refuses a member that changes the meaning of a name
# (x86_kernel_comm.inc) unless told otherwise.
FLAGS = [f for f in FAST_FLAGS if f != '-DNEO98_NO_UNICORN'] + [
    '-DNEO98_RUNTIME_CONTENT', '-D_GNU_SOURCE', '-Wno-changes-meaning']
for flag in ('-fno-omit-frame-pointer', '-mno-omit-leaf-frame-pointer'):
    if flag not in FLAGS: FLAGS.append(flag)


def package(name):
    """The extracted HaikuPorts package `name` under build/renku-deps."""
    file, digest = PACKAGES[name]
    folder = DEPS / name
    if (folder / '.PackageInfo').is_file():
        return folder
    DEPS.mkdir(parents=True, exist_ok=True)
    archive = DEPS / file
    if not archive.is_file():
        with urllib.request.urlopen(HAIKUPORTS + file, timeout=300) as response:
            archive.write_bytes(response.read())
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        archive.unlink()
        raise RuntimeError(f'{file}: checksum mismatch')
    folder.mkdir()
    subprocess.run(['package', 'extract', '-C', str(folder), str(archive)], check=True)
    return folder


def vulkan_objects(flags):
    """The renderer of the Linux hosts (tools/host_vulkan.cpp) and its shader
    translator, as native_app.vulkan_objects compiles them, with the shaders
    of tools/build_vulkan_shaders.py (the build machine's glslangValidator)."""
    from build_vulkan_shaders import generate
    generate()
    headers = package('vulkan_headers') / 'develop/headers'
    return compile_objects([(ROOT / 'tools/host_vulkan.cpp', 'host_vulkan'), (ROOT / 'tools/vulkan_program.cpp', 'vulkan_program'),
                            (ROOT / 'src/d3d_shader_msl.cpp', 'd3d_shader_msl')], [*flags, '-idirafter', str(headers)])


def vulkan_library():
    return str(package('vulkan_loader') / 'lib/libvulkan.so.1')


def toolchain():
    missing = [v for v in ('CXX', 'HAIKU_CROSS_CFLAGS', 'HAIKU_CROSS_LDFLAGS') if not os.environ.get(v)]
    if missing:
        raise SystemExit('Source the Renku cross toolchain (env.sh) first; missing ' + ', '.join(missing))
    return (os.environ['CXX'], shlex.split(os.environ['HAIKU_CROSS_CFLAGS']),
            shlex.split(os.environ['HAIKU_CROSS_LDFLAGS']))


def compile_objects(pairs, flags):
    """[(source, object name)] compiled with flags into build/renku/objects,
    again only when the source, a header it read or the flags changed."""
    cxx, cross, _ = toolchain()
    command = [cxx, *flags, *cross]
    tag = hashlib.sha256(' '.join(command).encode()).hexdigest()[:12]
    folder = OUT / 'objects'
    folder.mkdir(parents=True, exist_ok=True)

    def build(pair):
        source, name = pair
        obj = folder / f'{name}.{tag}.o'
        dep = obj.with_suffix('.d')
        if obj.is_file() and dep.is_file():
            listed = dep.read_text().replace('\\\n', ' ').split(':', 1)[1].split()
            if all(Path(p).is_file() and Path(p).stat().st_mtime <= obj.stat().st_mtime for p in listed):
                return obj
        subprocess.run([*command, '-MD', '-MF', str(dep), '-c', str(source), '-o', str(obj)], cwd=ROOT, check=True)
        return obj

    with ThreadPoolExecutor(os.cpu_count()) as workers:
        return list(workers.map(build, pairs))


def runtime_objects(direct=False):
    """The runtime as build_fast links it for the hives-only hosts."""
    export_contract_assets()
    arm64_table()
    from unicorn_dependencies import ensure
    ensure('unicorn')  # the pinned unicorn.h src/x86_cpu_unicorn.cpp includes
    names = [s for s in sources if s != 'registry' and not (direct and s == 'x86_cpu_unicorn')]
    flags = [*FLAGS, *(['-DNEO98_NO_UNICORN'] if direct else [])]
    objects = compile_objects([(ROOT / 'src/fiber_x86_64.S', 'fiber_x86_64.S')] +
                              [(ROOT / 'src' / f'{s}.cpp', s) for s in names], flags)
    objects += compile_objects([(ROOT / 'src/registry.cpp', 'registry')], [*flags, '-DNEO98_NO_REGISTRY_IMAGE'])
    if direct:
        # The direct engine of the cpu track, as fex_objects links it on Linux x64.
        # Its Linux headers come from tools/renku_linux (tools/renku_native.h).
        objects += compile_objects([(ROOT / 'tools/host_native_cpu.cpp', 'host_native_cpu'),
                                    (ROOT / 'tools/direct_bridge_renku.S', 'direct_bridge_renku.S')],
                                   [*flags, '-I', str(ROOT / 'tools/renku_linux')])
    return objects


def link(name, objects, libraries):
    cxx, _, cross_link = toolchain()
    binary = OUT / name
    # The 64 KiB aligned JIT pool (src/jit_memory.cpp) would give .bss a LOAD
    # segment with no file bytes of its own, which Renku's loader cannot map.
    # libgcc_s: the cross GCC links only the static libgcc, so crtbeginS.o's
    # weak __register_frame_info stays null, no unwind table is registered,
    # and every C++ throw ends in terminate().
    subprocess.run([cxx, *map(str, objects), *cross_link, '-Wl,-z,max-page-size=0x10000', *libraries, '-lgcc_s',
                    '-o', str(binary)], cwd=ROOT, check=True)
    print(f'Renku: {binary}')
    return binary


def dos_core():
    """The DOS machine's core, build/renku/libdosbox-pure.so: DOSBox Pure with
    the patches of tools/build_dosbox_pure.py, compiled with Renku's GCC
    (no -flto: the cross GCC has no LTO plugin) and linked with the exports
    that script gives the Linux library. tools/host_dos_vm.cpp opens one copy
    of it per DOS session. The clone is written only where a patched file
    changed, so compile_objects rebuilds only what changed."""
    import build_dosbox_pure as dbp
    from unicorn_dependencies import ensure
    ensure('dosbox-pure')
    source = OUT / 'dosbox-pure'
    if not (source / 'Makefile').is_file():
        dbp.clone_tree(source)
    files = {**{name: text.encode() for name, text in dbp.patched_sources().items()},
             'neo98_dbp.h': dbp.INTERFACE.read_bytes(),
             **{name: origin.read_bytes() for name, origin in dbp.EXTRA.items()}}
    for name, data in files.items():
        if not (source / name).is_file() or (source / name).read_bytes() != data:
            (source / name).write_bytes(data)
    flags = [f for f in dbp.FLAGS if f not in ('-flto', '-pthread', '-Wno-unknown-warning-option')]
    flags += ['-fPIC', '-I', str(source / 'include'), '-I', str(source)]
    objects = compile_objects([(source / name, 'dbp~' + name.replace('/', '~')) for name in dbp.sources()], flags)
    exports = OUT / 'dosbox-pure-exports.txt'
    exports.write_text('{ global: ' + ' '.join(name[1:] + ';' for name in dbp.EXPORTS) + ' local: *; };\n')
    cxx, _, cross_link = toolchain()
    core = OUT / 'libdosbox-pure.so'
    subprocess.run([cxx, '-shared', '-Wl,-Bsymbolic', '-Wl,--version-script=' + str(exports),
                    *map(str, objects), *cross_link, '-lgcc_s', '-o', str(core)], cwd=ROOT, check=True)
    print(f'Renku: {core}')
    return core


# The command-line runner, or with host the graphical one of Renku
# (tools/neo98_renku.cpp: BeAPI window and menus, Media Kit sound).
def build_cli(host=False):
    direct = os.environ.get('NEO98_RENKU_CPU') == 'direct'
    iconv = package('libiconv_devel')
    package('libiconv')
    flags = [*FLAGS, '-idirafter', str(iconv / 'develop/headers'), *(['-DNEO98_NO_UNICORN'] if direct else [])]
    main, name = ('neo98_renku', 'neo98-host') if host else ('neo98_cli', 'neo98-cli')
    # Vulkan 3D only with the direct engine: shaderc (Apache-2.0), which the
    # renderer loads, may not join GPL-2.0-only Unicorn, as on Linux.
    vulkan = host and direct and os.environ.get('NEO98_WITH_VULKAN', '1') == '1'
    if vulkan:
        flags.append('-DNEO98_WITH_VULKAN')
    if host:
        # The DOS machine (tools/linux_session.h's RefreshDos), with its core beside the host.
        from build_dosbox_pure import state_identity
        flags.append('-DNEO98_WITH_DOSBOX')
        core = dos_core()
    objects = compile_objects([(ROOT / f'tools/{main}.cpp', main)], flags)
    if host:
        objects += compile_objects([(ROOT / 'tools/host_dos_vm.cpp', 'host_dos_vm')],
                                   [*flags, f'-DNEO98_DOSBOX_CORE="{core.name}"',
                                    f'-DNEO98_DOS_CORE_ID="{state_identity()}"'])
    libraries = [str(DEPS / 'libiconv/lib/libiconv.so.2'), '-lnetwork', '-lbsd']
    if host:
        libraries += ['-lbe', '-lmedia', '-ltracker']
    if vulkan:
        objects += vulkan_objects(flags)
        libraries.append(vulkan_library())
    if not direct:
        libraries.insert(0, str(package('unicorn') / 'lib/libunicorn.so.2'))
    return link(name, [*objects, *runtime_objects(direct)], libraries)


# The tests of tools/ that need no Windows files, with the sources of src/
# each links, as their tools/test_*.py build them (CMakeLists.txt for the
# first three). 'cpu' links the CPU layer with Unicorn; 'dir' passes a new
# empty folder. No sanitizers: GCC has none on Renku.
CPU = ['src/x86_cpu.cpp', 'src/x86_cpu_unicorn.cpp', 'src/x86_address_space.cpp']
TESTS = {
    'test_fiber': ['src/fiber.cpp', 'src/fiber_x86_64.S'],
    'test_opengl_arrays': ['src/opengl_context.cpp'],
    'test_linux_scroll': [],
    'test_address_space': ['cpu'],
    'test_cpu_bound': ['cpu'],
    'test_cpu_code_flush': ['cpu'],
    'test_cpu_mixed_page': ['cpu'],
    'test_cpu_nested_run': ['cpu'],
    'test_cpu_page_rights': ['cpu'],
    'test_cpu_reserved_opcodes': ['cpu'],
    'test_cpu_segment_load': ['cpu'],
    'test_cpu_self_patch': ['cpu'],
    'test_x87_precision': ['cpu'],
    'test_code_page_import': ['src/win98_nls.cpp'],
    'test_selector_runs': [],
    'test_version_language_native': [],
    'test_resource_language_native': [],
    'test_wave_queue_mixer': ['src/sound_mixer.cpp'],
    'test_host_keymap': ['dir'],
    'test_host_volume_names': ['dir'],
    'test_host_volume_outside': ['dir'],
    # Vulkan, with the build's driver (lavapipe in the test VMs); no window but the last.
    'test_vulkan': ['vulkan'],
    'test_dos_voodoo_vulkan': ['vulkan', 'src/dos_voodoo.cpp'],
    'test_d3d_shader_msl': ['vulkan'],
    'test_vulkan_present_renku': ['vulkan'],
}


def build_test(name):
    flags = [f for f in FLAGS if not f.startswith('-std=')] + ['-std=c++20', '-O1', '-UNDEBUG', '-I', str(ROOT / 'tools')]
    parts = TESTS[name]
    sources = [s for s in parts if s not in ('cpu', 'dir', 'vulkan')] + (CPU if 'cpu' in parts else [])
    libraries = []
    if 'vulkan' in parts:
        flags += ['-DNEO98_WITH_VULKAN', '-DNEO98_SHADER_VULKAN', '-idirafter', str(package('vulkan_headers') / 'develop/headers')]
    objects = compile_objects([(ROOT / 'tools' / f'{name}.cpp', name)] +
                              [(ROOT / s, Path(s).name) for s in sources], flags)
    if 'vulkan' in parts:
        objects += vulkan_objects(FLAGS)
        libraries += [vulkan_library(), '-lbe']
    if 'cpu' in parts:
        from unicorn_dependencies import ensure
        ensure('unicorn')
    if 'cpu' in parts:
        libraries.append(str(package('unicorn') / 'lib/libunicorn.so.2'))
    return link(name, objects, libraries)


RUNNER = r'''#!/bin/sh
# Runs the tests renku_app.py built, from their folder: libunicorn.so.2 in lib/.
cd "$(dirname "$0")"; passed=0; failed=""
for line in %s; do
    name=${line%%:*}; argument=
    [ "${line#*:}" = dir ] && { rm -rf "work/$name"; mkdir -p "work/$name"; argument="work/$name"; }
    ./$name $argument > "work/$name.log" 2>&1; status=$?
    if [ $status = 0 ]; then passed=$((passed + 1)); echo "PASS $name"
    else failed="$failed $name"; echo "FAIL $name (exit $status, work/$name.log)"; fi
done
echo "$passed passed; failed:${failed:- none}"
[ -z "$failed" ]
'''


def main():
    names = sys.argv[1:]
    if names == ['--host']:
        build_cli(host=True)
        return 0
    if names == ['--tests']:
        names = list(TESTS)
        (OUT / 'work').mkdir(parents=True, exist_ok=True)
        runner = OUT / 'run-tests.sh'
        runner.write_text(RUNNER % ' '.join(f"{n}:{'dir' if 'dir' in TESTS[n] else '-'}" for n in names))
        runner.chmod(0o755)
    unknown = [n for n in names if n not in TESTS]
    if unknown:
        raise SystemExit('Unknown test: ' + ', '.join(unknown) + '; known: ' + ', '.join(TESTS))
    if not names:
        build_cli()
    for name in names:
        build_test(name)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
