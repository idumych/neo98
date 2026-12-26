#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Cross-builds the direct CPU backend tests for Renku x86_64.
#
#     . <toolchain>/env.sh; bash tools/renku_cpu_tests.sh [out-dir]
#
# Needs the Renku cross compiler (x86_64-unknown-haiku-g++ with
# HAIKU_CROSS_CFLAGS/LDFLAGS from env.sh). Copy the binaries to Renku and run
# them there with NEO98_CPU=native NEO98_NATIVE_MODE=direct (the only mode:
# Renku has no ptrace). Renku links programs like shared objects, and Neo98's
# 64 KiB aligned JIT pool would give .bss a LOAD segment of its own with no file
# bytes, which the runtime loader cannot map: hence max-page-size=0x10000.
set -e
cd "$(dirname "$0")/.."
OUT=${1:-build/renku-cpu}
mkdir -p "$OUT"
CXX="x86_64-unknown-haiku-g++ -std=c++20 -O1 -g -UNDEBUG -DNEO98_NO_UNICORN -Itools/renku_linux $HAIKU_CROSS_CFLAGS"
LINK="$HAIKU_CROSS_LDFLAGS -Wl,-z,max-page-size=0x10000"
CPU="src/x86_cpu.cpp src/x86_address_space.cpp src/jit_memory.cpp tools/host_native_cpu.cpp tools/direct_bridge_renku.S"
FIBER="src/fiber.cpp src/fiber_x86_64.S"
for test in native_cpu cpu_switch cpu_nested_run cpu_self_patch; do
    $CXX tools/test_$test.cpp $CPU -o "$OUT/test_$test" $LINK &
done
$CXX tools/test_direct_yield.cpp $FIBER $CPU -o "$OUT/test_direct_yield" $LINK &
$CXX tools/test_direct_bridge.cpp tools/direct_bridge_renku.S -o "$OUT/test_direct_bridge" $LINK &
$CXX tools/test_fiber.cpp $FIBER -o "$OUT/test_fiber" $LINK &
failed=0
for job in $(jobs -p); do wait "$job" || failed=1; done
exit $failed
