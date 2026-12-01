/* hklogic.h - FNKEYS decisions, without Windows (host-tested). The keys'
 * codes and the brightness levels are the machine's (machine.h). */
#ifndef HKLOGIC_H
#define HKLOGIC_H
#include "machine.h"

#define HK_NONE         0
#define HK_MUTE         1
#define HK_VOL_DOWN     2
#define HK_VOL_UP       3
#define HK_BRIGHT_DOWN  4
#define HK_BRIGHT_UP    5

/* brightness levels: the machine's LBB values (backlight scale), darkest first */
#define HK_LEVELS       MACHINE_BL_LEVELS
#define HK_LEVEL_BOOT   MACHINE_BL_LEVEL_BOOT
extern const unsigned char hk_lbb[HK_LEVELS];

/* keyboard hook lParam -> the Fn volume keys (the machine's extended scan
 * codes); HK_NONE for everything else */
int hk_scan_action(unsigned long lparam);
int hk_key_up(unsigned long lparam);

/* keyboard hook lParam -> what a plain F key does when the keys work
 * without Fn (the machine's F key for each action); HK_NONE for everything else */
int hk_plain_action(unsigned long lparam);

/* the function key an action stands for (2 = F2), 0 for none */
int hk_action_fkey(int action);

/* the EC's hotkey code (HKDA) after the hotkey event: a press is an
 * action, a release (and anything else) HK_NONE */
int hk_ec_action(unsigned hkda);

int hk_level_near(unsigned lbb);            /* nearest level for an LBB value */
int hk_level_step(int level, int action);   /* HK_BRIGHT_DOWN / UP, clamped */

/* 16 volume steps over [min, max] */
unsigned long hk_vol_step(unsigned long cur, unsigned long min, unsigned long max, int up);
unsigned hk_vol_bars(unsigned long cur, unsigned long min, unsigned long max);   /* 0..16 */

#endif
