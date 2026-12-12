#!/bin/sh
set -eu
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
set -- -DAC_LAZY_JIT -DRECOMP_CPU_STRUCT -DRECOMP_TLS=__thread -DRECOMP_X87_WINDOW -Iruntime/src -Iruntime/include -Ithird_party/recomp32
cc "$@" -fsyntax-only runtime/src/sims_compat.c
cc "$@" -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -pthread tests/initializers.c runtime/src/loader.c -o "$dir/test"
"$dir/test"
echo 'CRT initializer tests passed'
