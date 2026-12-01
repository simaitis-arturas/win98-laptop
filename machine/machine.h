/* machine.h - the laptop model, for every driver and program here.
 *
 *   programs/fnkeys     FNKEYS.EXE, FNHOOK.DLL     Fn keys: volume, brightness
 *   programs/lapmgr     LAPMGR.EXE                 processor speed, battery, card drives
 *   drivers/w98keys     W98KEYS.VXD                embedded controller, backlight
 *   drivers/w98cpu      W98CPU.VXD                 processor idle, speed, temperature
 *   ------------------------------------------------------------- machine.h
 *   machine/vaio_vpcw11.h                          the Sony VAIO VPCW11S1E
 *
 * Nothing in drivers/ or programs/ knows which laptop it runs on: the
 * embedded controller's addresses and codes, the Fn keys' scan codes, the
 * backlight's register and levels and the battery's bytes are all in the
 * machine file, and tools/check_layers.sh fails the build if one of them
 * appears anywhere else. Another laptop is another machine file, chosen
 * with -DMACHINE_FILE='"other.h"'. (The processor driver is not about the
 * laptop but about the processor: it checks for the Atom N2xx itself.)
 *
 * A machine file defines, all as constants (the VxDs use them too):
 *   MACHINE_NAME
 *   MACHINE_SCAN_MUTE, _VOL_DOWN, _VOL_UP      Fn key extended scan codes
 *   MACHINE_FKEY_MUTE ... _BRIGHT_UP           the F key that carries each action
 *   MACHINE_EC_ENHK, _ENHK_BITS, _ENCR, _ENCR_BITS
 *                                              EC bytes and bits that switch hotkey
 *                                              reporting on (the only EC writes allowed)
 *   MACHINE_EC_HOTKEY_EVENT, MACHINE_EC_HKDA,
 *   MACHINE_HKDA_BRIGHT_DOWN, _BRIGHT_UP       the hotkey event and its codes
 *   MACHINE_BL_PCI_DEV, _FN, _ID, _LBB, _MIN   the backlight register
 *   MACHINE_BL_LEVELS, _LEVEL_BOOT, _TABLE     brightness levels
 *   MACHINE_EC_BATD_LO, _HI, _ABST, _RSOC,
 *   MACHINE_BATD_PRESENT, _AC, MACHINE_ABST_CHARGING
 *                                              the battery's EC bytes and bits
 */
#ifndef MACHINE_H
#define MACHINE_H

#ifndef MACHINE_FILE
#define MACHINE_FILE "vaio_vpcw11.h"
#endif
#include MACHINE_FILE

#endif
