#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Cross-build the DOS machine's own tests for Renku OS, with a script that runs them there.

The tests of tools/test_dos_*.py that need neither Windows nor a display: the
DOSBox Pure core behind tools/host_dos_vm.cpp (the probe of
tools/test_dosbox_pure_core.py with the fixtures of the DPMI and timer tests),
and the provider's own native tests. Each is built as its test_*.py builds it,
with Renku's GCC in place of clang and without sanitizers (GCC has none on
Renku), and the script checks what the test_*.py checks. Renku has no Python
and no nasm, so the fixtures are assembled here (nasm on PATH).

    . /path/to/tc/env.sh
    python3 tools/renku_dos_tests.py      # build/renku/dos-tests/, with run.sh
    # copy that folder to Renku, then: sh run.sh

The tests of the whole host (test_dos_*_host.py) drive neo98-host through
NEO98_HOST_INPUT, which the Renku host does not read yet; they are not here.
"""
import shutil
import subprocess
import sys

from renku_app import OUT, ROOT, FLAGS, compile_objects, dos_core, link

TESTS = OUT / 'dos-tests'
# What tools/test_dosbox_pure_core.py links beside its main file.
PROVIDER = ['tools/host_dos_vm.cpp', 'src/dos_vm.cpp', 'src/sound_synth.cpp', 'src/sound_microphone.cpp',
            'src/sound_mixer.cpp', 'src/pc_speaker.cpp', 'src/volume.cpp']
# The probe runs of the core: (label, fixture source or None, command, extra
# probe arguments); each passes with exit code 42.
PROBES = [
    ('dpmi-nt', 'dos_dpmi_nt_fixture.asm', 'DPMINT.COM', ''),
    ('dpmi-nested-irq', 'dos_dpmi_nested_irq_fixture.asm', 'DPMINEST.COM', ''),
    ('dpmi-client-16', 'dos_dpmi_client_fixture.asm', 'DPMICL.COM', ''),
    ('dpmi-client-32', None, 'DPMICL.COM X', ''),
    ('dpmi-client-end', None, 'ENDCHK.BAT', ''),
    ('pit-counter', 'dos_pit_counter_fixture.asm', 'PITCNT.COM', '--option cpu_core=dynamic'),
]
FIXTURE_NAMES = {'dos_dpmi_nt_fixture.asm': 'DPMINT.COM', 'dos_dpmi_nested_irq_fixture.asm': 'DPMINEST.COM',
                 'dos_dpmi_client_fixture.asm': 'DPMICL.COM', 'dos_pit_counter_fixture.asm': 'PITCNT.COM'}

RUNNER = r'''#!/bin/sh
# The DOS machine's tests on Renku, built by tools/renku_dos_tests.py.
cd "$(dirname "$0")"; passed=0; failed=""
result() { if [ "$1" = 0 ]; then passed=$((passed + 1)); echo "PASS $2"; else failed="$failed $2"; echo "FAIL $2 (logs/$2.log)"; fi; }
mkdir -p logs
# tools/test_dosbox_pure_core.py: HELLO.COM twice in one process, its line on the screen, code 42.
./probe-dosbox-pure --drive C=drive --command HELLO.COM --seconds 30 --twice > logs/core-hello.log 2>&1
ok=0; for run in first second; do
    grep -q "^DOSBOX TEXT $run columns=80 rows=25 hello=1" logs/core-hello.log || ok=1
    grep -q "^DOSBOX PROBE $run .* finished=1 exit=42 crashed=0" logs/core-hello.log || ok=1
done; result $ok core-hello
while IFS='|' read -r name command options; do
    ./probe-dosbox-pure --drive C=drive --command "$command" --seconds 30 $options > logs/$name.log 2>&1
    grep -q "^DOSBOX PROBE first .* finished=1 exit=42 crashed=0" logs/$name.log; result $? $name
done <<EOF
%s
EOF
# tools/test_dos_drive_refresh.py, test_dos_audio_latency.py, test_dos_sound_pacer.py,
# test_dos_resume_frames.py, test_dos_microphone_rate.py: their exit code.
./test_dos_drive_refresh refresh/first refresh/second > logs/drive-refresh.log 2>&1; result $? drive-refresh
./test_dos_audio_latency latency > logs/audio-latency.log 2>&1; result $? audio-latency
./test_dos_sound_pacer > logs/sound-pacer.log 2>&1; result $? sound-pacer
./test_dos_resume_frames > logs/resume-frames.log 2>&1; result $? resume-frames
./test_dos_microphone_rate > logs/microphone-rate.log 2>&1; result $? microphone-rate
echo "$passed passed; failed:${failed:- none}"
[ -z "$failed" ]
'''


def main():
    if not shutil.which('nasm'):
        raise SystemExit('nasm is needed for the fixtures')
    sys.path.insert(0, str(ROOT / 'tools'))
    from test_dosbox_pure_core import HELLO
    from test_dos_microphone_rate import SOURCE as MICROPHONE
    shutil.rmtree(TESTS, ignore_errors=True)
    drive = TESTS / 'drive'
    for folder in (drive, TESTS / 'refresh/first', TESTS / 'refresh/second', TESTS / 'latency'):
        folder.mkdir(parents=True)
    (drive / 'HELLO.COM').write_bytes(HELLO)
    for source, name in FIXTURE_NAMES.items():
        subprocess.run(['nasm', '-f', 'bin', '-o', str(drive / name), str(ROOT / 'tools' / source)], check=True)
    (drive / 'ENDCHK.BAT').write_bytes(b'@ECHO OFF\r\nDPMICL.COM E\r\nDPMICL.COM C\r\n')
    # The programs of tools/test_dos_drive_refresh.py and test_dos_audio_latency.py.
    (TESTS / 'refresh/first/WAIT.COM').write_bytes(bytes.fromhex('b400cd16b8074ccd21'))
    (TESTS / 'refresh/first/DONE.COM').write_bytes(bytes.fromhex('b82a4ccd21'))
    (TESTS / 'refresh/second/DONE.COM').write_bytes(bytes.fromhex('b82b4ccd21'))
    (TESTS / 'latency/TONE.COM').write_bytes(bytes.fromhex(
        'b0b6e643b8a904e64288e0e642e4610c03e661b400cd16e46124fce661b400cd16b8004ccd21'))

    shutil.copy2(dos_core(), TESTS / 'libdosbox-pure.so')
    base = [f for f in FLAGS if not f.startswith('-std=')] + ['-O1', '-UNDEBUG']
    provider = compile_objects([(ROOT / s, 'dostest~' + s.replace('/', '~')) for s in PROVIDER],
                               [*base, '-std=c++17', '-DNEO98_DOSBOX_CORE="libdosbox-pure.so"'])
    for name in ('probe_dosbox_pure', 'test_dos_drive_refresh', 'test_dos_audio_latency'):
        main_object = compile_objects([(ROOT / f'tools/{name}.cpp', 'dostest~' + name)], [*base, '-std=c++17'])
        built = link(f'dos-tests/{name}', [*main_object, *provider], ['-lnetwork'])
        if name == 'probe_dosbox_pure':
            built.rename(TESTS / 'probe-dosbox-pure')
    pacer = compile_objects([(ROOT / 'tools/test_dos_sound_pacer.cpp', 'dostest~pacer')],
                            [*base, '-std=c++17', '-I', str(ROOT / 'src')])
    link('dos-tests/test_dos_sound_pacer', pacer, [])
    core_include = OUT / 'dosbox-pure'
    frames = compile_objects([(ROOT / 'tools/test_dos_resume_frames.cpp', 'dostest~frames'),
                              (ROOT / 'third_party/dosbox-pure/src/dbp_serialize.cpp', 'dostest~dbp_serialize')],
                             # Hidden: Renku links a program as a shared object, whose exported
                             # functions --gc-sections would keep.
                             [*base, '-std=gnu++11', '-ffunction-sections', '-fdata-sections', '-fvisibility=hidden',
                              '-I', str(ROOT / 'tools'), '-I', str(core_include / 'include')])
    link('dos-tests/test_dos_resume_frames', frames, ['-Wl,--gc-sections'])
    microphone = TESTS / 'microphone_rate.cpp'
    microphone.write_text(MICROPHONE)
    mic = compile_objects([(microphone, 'dostest~microphone')],
                          [*base, '-std=c++17', f'-DNEO98_MICROPHONE_SOURCE="{ROOT / "tools/host_dos_microphone.inc"}"'])
    link('dos-tests/test_dos_microphone_rate', mic, [])
    microphone.unlink()
    runner = TESTS / 'run.sh'
    runner.write_text(RUNNER % '\n'.join(f'{label}|{command}|{options}' for label, _, command, options in PROBES))
    runner.chmod(0o755)
    print(f'Renku: {TESTS}; copy it to Renku and run sh run.sh')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
