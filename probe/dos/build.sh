#!/bin/sh
# Build LAPDOS.COM, the laptop probe for plain DOS (lapdos.c).
#   ./build.sh [outdir]      default: ../../build
# gcc -m16 makes real-mode code; the linker lays it out from 100h and objcopy
# takes it out of the PE wrapper the mingw linker insists on.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/../../build}
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
i686-w64-mingw32-gcc -m16 -march=i386 -Os -ffreestanding -fno-builtin -fno-pic -fno-stack-protector \
    -fno-asynchronous-unwind-tables -mno-stack-arg-probe -fno-ident -Wall -Wextra \
    -c "$here/lapdos.c" -o "$work/lapdos.o"
i686-w64-mingw32-ld -T "$here/lapdos.ld" --image-base 0 --section-alignment 16 --file-alignment 16 \
    -e _start -o "$work/lapdos.pe" "$work/lapdos.o"
i686-w64-mingw32-objcopy -O binary -j .text "$work/lapdos.pe" "$out/LAPDOS.COM"
ls -l "$out/LAPDOS.COM"
