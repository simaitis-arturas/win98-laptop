#!/bin/sh
# Nothing in drivers/ or programs/ knows the laptop model (machine/machine.h):
# none of the machine file's numbers may appear there as a number. The
# processor driver checks its own processor model; that is not the laptop's.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
# the VAIO VPCW11S1E's: EC bytes D4 D6 56 63 64 72 77, event 94, hotkey codes
# 85 86, graphics 27AE / LBB F4 / E2, its scan codes as case labels
if grep -n -i -E '\b0x(D4|D6|56|63|64|72|77|94|85|86|F4|E2)\b|27AE|case 0x(20|2E|30|3C|3D|3E|3F|40):' \
        "$root"/drivers/*/*.c "$root"/drivers/*/*.h "$root"/programs/*/*.c "$root"/programs/*/*.h |
        grep -v -E '^[^:]+:[0-9]+:\s*(/?\*|//)'; then
    echo "check_layers: a laptop's number outside machine/ (above): give it a name in the machine file" >&2
    exit 1
fi
