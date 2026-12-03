# win98-laptop: a laptop's own controls on Windows 98 SE

Windows 98 runs the Sony VAIO VPCW11S1E without ACPI, so nothing in Windows
knows its Fn keys, its backlight, its battery or how to slow its processor
down. These drivers and programs do. Unofficial: not made or supported by
Sony, Intel or Microsoft.

| Folder | What | State |
|---|---|---|
| `drivers/w98keys/` | `W98KEYS.VXD`: the embedded controller (read; the hotkey bytes and nothing else written; events) and the backlight register | works on the VAIO |
| `drivers/w98cpu/` | `W98CPU.VXD`: halts the processor when Windows is idle (HLT or MWAIT C2), switches SpeedStep high / low, reads the thermal sensor. Only on the Intel Atom N2xx; elsewhere it only halts | works on the VAIO |
| `programs/fnkeys/` | `FNKEYS.EXE` + `FNHOOK.DLL` (FnKeys): volume, mute and brightness on the Fn keys, with a bar on screen; Fn Lock | works on the VAIO |
| `programs/lapmgr/` | `LAPMGR.EXE` (Laptop Manager): processor speed (Auto / Eco / Performance) and temperature in the tray, the battery icon, Fn Lock, hiding empty card drives and their letters | works on the VAIO; the battery has only been seen as "no battery" |
| `probe/` | `LAPPROBE.EXE` + `W98PROBE.VXD`: reads what a machine file for a new laptop is worked out from (the model, the BIOS's ACPI tables, the embedded controller's bytes, the backlight registers, the Fn keys' scan codes and events) and writes it next to itself. Read only; Setup does not install it `probe/dos/` is `LAPDOS.COM`, the same from plain DOS, for a laptop whose Fn keys stop Windows | `LAPPROBE` loaded and ran on a Samsung netbook, which then froze when Fn keys were pressed; `LAPDOS.COM` runs in QEMU under FreeDOS (tables saved, DSDT decompiles, keys logged) and has not run on a laptop |
| `machine/` | `machine.h`, and `vaio_vpcw11.h`: every number that belongs to this laptop model | |
| `tests/` | host tests | |
| `tools/` | `mkvxd.py` (links a VxD without the DDK), `check_layers.sh` | |
| `common/rt.c` | the few C runtime pieces the programs need | |

## Layers

    programs/    FnKeys, Laptop Manager       Windows: hook, mixer, tray, registry
    drivers/     W98KEYS.VXD, W98CPU.VXD      ring 0: ports, MSRs, idle
    ------------------------------------------------- machine/machine.h
    machine/vaio_vpcw11.h                     the Sony VAIO VPCW11S1E

Nothing in `drivers/` or `programs/` knows which laptop it runs on. The
embedded controller's addresses, the hotkey event and its codes, the Fn
keys' scan codes and which F key carries which action, the backlight
register and its levels, and the battery's bytes are all in the machine
file. Another laptop is another machine file, built with
`-DMACHINE_FILE='"other.h"'`; `machine.h` lists what one must define.
`tools/check_layers.sh` fails the build if a machine number appears
anywhere else.

The processor driver is about the processor, not the laptop: it checks
for the Atom N2xx itself.

When the code moved here and was split this way, all five files still
built byte-identical to the ones that run on the VAIO.

## Build

    ./build.sh [outdir]

runs the host tests (Fn keys and levels, processor speed and load, battery)
and builds the five files (default: `build/`). Needs `clang`, `python3` and
`mingw-w64` (`i686-w64-mingw32-gcc`).

## What is not here

`SETUP.EXE`, which installs these on the computer, is in the
[win98-pc](https://github.com/simaitis-arturas/win98-pc) repository, which keeps the built files from here
(`machines/<model>/win98-laptop/`). No vendor file is in this repository, and
none may be added.

## Licence

MIT: see `LICENSE`.
