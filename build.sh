#!/bin/sh
# Builds the laptop's drivers and programs and runs the host tests:
#
#   drivers/   W98KEYS.VXD   embedded controller and backlight port I/O
#              W98CPU.VXD    processor idle, SpeedStep, thermal sensor
#   programs/  FNKEYS.EXE    Fn keys: volume, mute, brightness
#              FNHOOK.DLL    its system-wide keyboard hook
#              LAPMGR.EXE    Laptop Manager: processor speed, battery, card drives
#   probe/     LAPPROBE.EXE  reads what a new laptop's machine file needs,
#              W98PROBE.VXD  read only (not installed by Setup)
#              LAPDOS.COM    the same from plain DOS
#
# for the machine in machine/ (MACHINE_FILE, default the VAIO VPCW11S1E).
#
#   ./build.sh [outdir]       default outdir: ./build
#
# Needs: clang, i686-w64-mingw32-gcc (brew install mingw-w64), python3.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/build}
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
K=$here/programs/fnkeys
M=$here/programs/lapmgr
INC="-I$here/machine -I$here/drivers/w98keys -I$here/drivers/w98cpu -I$K -I$M"

# ---- the layers stay apart
"$here/tools/check_layers.sh"

# ---- host tests: Fn keys and levels, processor speed and load, battery
# shellcheck disable=SC2086
cc -Wall -Wextra $INC -o "$work/test_hk" "$here/tests/test_hk.c" "$K/hklogic.c"
"$work/test_hk"
# shellcheck disable=SC2086
cc -Wall -Wextra $INC -o "$work/test_cpu" "$here/tests/test_cpu.c" "$M/cpulogic.c"
"$work/test_cpu"
# shellcheck disable=SC2086
cc -Wall -Wextra $INC -o "$work/test_battery" "$here/tests/test_battery.c" "$M/battery.c"
"$work/test_battery"

# ---- the VxDs: clang for i686 COFF, linked to LE by tools/mkvxd.py
vxd() {
    # shellcheck disable=SC2086
    clang -target i686-pc-windows-msvc -march=i486 -mno-sse -mno-mmx -O2 \
          -ffreestanding -fno-builtin -fno-stack-protector \
          -fno-asynchronous-unwind-tables -fno-ident -Wall -Wextra $INC \
          -c "$1" -o "$work/$2.obj"
    python3 -I "$here/tools/mkvxd.py" "$work/$2.obj" "$out/$3" "$4" "$5" >/dev/null
}
vxd "$here/drivers/w98keys/w98keys.c" w98keys W98KEYS.VXD W98KEYS "W98KEYS Fn key VxD"
vxd "$here/drivers/w98cpu/w98cpu.c" w98cpu W98CPU.VXD W98CPU "W98CPU processor power VxD"

# ---- the programs: Win32, no C runtime
CC=i686-w64-mingw32-gcc
UCFLAGS="-Os -march=i586 -mno-sse -mno-mmx -fno-stack-protector -fno-asynchronous-unwind-tables
         -mno-stack-arg-probe -fno-builtin -Wall -Wextra -Wno-unused-parameter
         -DWINVER=0x0400 -D_WIN32_WINNT=0x0400 $INC"
W98LINK="-nostdlib -Wl,--major-os-version,4 -Wl,--minor-os-version,0
         -Wl,--disable-dynamicbase -Wl,--disable-nxcompat -Wl,--no-insert-timestamp -Wl,--strip-all"
printf '1 ICON "%s/fnkeys.ico"\n' "$K" > "$work/fnkeys.rc"
i686-w64-mingw32-windres "$work/fnkeys.rc" -O coff -o "$work/fnkeys_res.o"
# shellcheck disable=SC2086
$CC $UCFLAGS -DRT_GUI -o "$out/FNKEYS.EXE" "$K/fnkeys.c" "$K/hklogic.c" \
    "$here/common/rt.c" "$work/fnkeys_res.o" \
    $W98LINK -mwindows -Wl,--subsystem,windows:4.0 -e _WinMainCRTStartup \
    -lwinmm -ladvapi32 -lgdi32 -luser32 -lkernel32 -lgcc
# shellcheck disable=SC2086
$CC $UCFLAGS -shared -o "$out/FNHOOK.DLL" "$K/fnhook.c" "$K/hklogic.c" \
    $W98LINK -Wl,--subsystem,windows:4.0 -Wl,--kill-at -Wl,--image-base,0x10E00000 \
    -e _DllMainCRTStartup@12 -luser32 -lkernel32 -lgcc
printf '1 ICON "%s/lapmgr.ico"\n' "$M" > "$work/lapmgr.rc"
i686-w64-mingw32-windres "$work/lapmgr.rc" -O coff -o "$work/lapmgr_res.o"
# shellcheck disable=SC2086
$CC $UCFLAGS -DRT_GUI -o "$out/LAPMGR.EXE" "$M/lapmgr.c" "$M/cpulogic.c" "$M/battery.c" \
    "$here/common/rt.c" "$work/lapmgr_res.o" \
    $W98LINK -mwindows -Wl,--subsystem,windows:4.0 -e _WinMainCRTStartup \
    -lshell32 -ladvapi32 -lgdi32 -luser32 -lkernel32 -lgcc

# ---- the probe: what a machine file for a new laptop is worked out from
P=$here/probe
vxd "$P/w98probe.c" w98probe W98PROBE.VXD W98PROBE "W98PROBE read-only hardware probe VxD"
# shellcheck disable=SC2086
$CC $UCFLAGS -I"$P" -DRT_GUI -o "$out/LAPPROBE.EXE" "$P/lapprobe.c" "$here/common/rt.c" \
    $W98LINK -mwindows -Wl,--subsystem,windows:4.0 -e _WinMainCRTStartup \
    -lgdi32 -luser32 -lkernel32 -lgcc

"$P/dos/build.sh" "$out" >/dev/null     # LAPDOS.COM: the same from plain DOS

ls -l "$out/W98PROBE.VXD" "$out/LAPPROBE.EXE" "$out/LAPDOS.COM"
ls -l "$out/W98KEYS.VXD" "$out/W98CPU.VXD" "$out/FNKEYS.EXE" "$out/FNHOOK.DLL" "$out/LAPMGR.EXE"
