/* vaio_vpcw11.h - the Sony VAIO VPCW11S1E: everything the drivers and
 * programs here know about this laptop model. Found with FNTEST and from
 * the VAIO's DSDT (its embedded controller fields EC0) and BIOS.
 *
 * Constants only, so that the VxDs can use it too. machine.h says what a
 * machine file has to define. */
#ifndef VAIO_VPCW11_H
#define VAIO_VPCW11_H

#define MACHINE_NAME            "Sony VAIO VPCW11S1E"

/* ---- Fn keys
 * Fn+F2 / F3 / F4 arrive from the keyboard as extended scan codes; plain
 * D (20h), C (2Eh) and B (30h) are the same codes without E0. */
#define MACHINE_SCAN_MUTE       0x20    /* E0 20: Fn+F2 */
#define MACHINE_SCAN_VOL_DOWN   0x2E    /* E0 2E: Fn+F3 */
#define MACHINE_SCAN_VOL_UP     0x30    /* E0 30: Fn+F4 */
/* the F key that carries each action, as printed on the keyboard:
 * F2 mute, F3 volume down, F4 volume up, F5 / F6 brightness down / up */
#define MACHINE_FKEY_MUTE       2
#define MACHINE_FKEY_VOL_DOWN   3
#define MACHINE_FKEY_VOL_UP     4
#define MACHINE_FKEY_BRIGHT_DOWN 5
#define MACHINE_FKEY_BRIGHT_UP  6

/* Fn+F5 / F6 come from the embedded controller once its hotkey reporting is
 * on (ENHK bit 0 and both ENCR bits set): event 94h, with the key in HKDA */
#define MACHINE_EC_ENHK         0xD4    /* EC0.ENHK */
#define MACHINE_EC_ENHK_BITS    0x01
#define MACHINE_EC_ENCR         0xD6    /* EC0.ENCR: events 94h and 95h */
#define MACHINE_EC_ENCR_BITS    0x03
#define MACHINE_EC_HOTKEY_EVENT 0x94
#define MACHINE_EC_HKDA         0x56    /* EC0.HKDA */
#define MACHINE_HKDA_BRIGHT_DOWN 0x85   /* Fn+F5 pressed (05h: released) */
#define MACHINE_HKDA_BRIGHT_UP  0x86    /* Fn+F6 pressed (06h: released) */

/* ---- backlight
 * LBB, the 945GSE graphics chip's backlight scale (PCI 00:02.0 F4h);
 * Sony's BIOS brightness SMI does not answer without ACPI. Sony's own nine
 * steps (_BCL 4 % ... 100 %), level 0 kept visible (8 %); level 7 is E2h,
 * what the BIOS sets at power on. */
#define MACHINE_BL_PCI_DEV      2
#define MACHINE_BL_PCI_FN       0
#define MACHINE_BL_PCI_ID       0x27AE8086ul    /* 945GSE / 945GME graphics */
#define MACHINE_BL_LBB          0xF4
#define MACHINE_BL_MIN          0x10            /* lower is refused: the screen would go dark */
#define MACHINE_BL_LEVELS       9
#define MACHINE_BL_LEVEL_BOOT   7
#define MACHINE_BL_TABLE        { 0x14, 0x29, 0x47, 0x66, 0x85, 0xA3, 0xC2, 0xE2, 0xFF }

/* ---- battery (EC0 fields, as the DSDT's SELE and UPBS read them) */
#define MACHINE_EC_BATD_LO      0x63    /* BATD: bit 0 a battery is in, */
#define MACHINE_EC_BATD_HI      0x64    /*       bits 6, 7 mains power */
#define MACHINE_EC_ABST         0x72    /* ABST: bit 0 being charged */
#define MACHINE_EC_RSOC         0x77    /* RSOC: the charge in percent */
#define MACHINE_BATD_PRESENT    0x0001
#define MACHINE_BATD_AC         0x00C0
#define MACHINE_ABST_CHARGING   0x01

#endif
