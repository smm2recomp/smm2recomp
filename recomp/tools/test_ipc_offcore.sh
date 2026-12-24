#!/bin/bash
# Tests for runtime/kernel.c's "file system requests off the core" (tools/test_ipc_offcore.c): kernel.c on its own, with
# stubs for the rest of the runtime, once per setting of RECOMP_IPC_KEEPS_CORE (the switch is read once a run).
# Usage: tools/test_ipc_offcore.sh   (CC: the compiler, default clang; on Windows: build/zig/zig.exe cc)
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
mkdir -p build/kernel_test
${CC:-clang} -std=gnu11 -Wall -Werror -Wno-unused-function -O1 -g -pthread -fno-strict-aliasing \
    -Iruntime runtime/kernel.c tools/test_ipc_offcore.c -o build/kernel_test/test_ipc_offcore
fail=0
run() {  # run <expected free|held> <busy ms> [VAR=value...]
    local expect=$1 busy=$2; shift 2
    echo "== ${*:-(no switch)}, the core's other thread busy $busy ms at a time: expect core $expect"
    env -u RECOMP_IPC_KEEPS_CORE -u RECOMP_NO_CORES RECOMP_IPC_STATS=1 "$@" build/kernel_test/test_ipc_offcore "$expect" "$busy" || fail=1
}
run free 0
run held 0 RECOMP_IPC_KEEPS_CORE=1
run free 5
run held 5 RECOMP_IPC_KEEPS_CORE=1
[ $fail = 0 ] && echo "all ok" || { echo "FAILED"; exit 1; }
