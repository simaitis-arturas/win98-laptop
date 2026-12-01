/* test_hk.c - host tests for hklogic.c */
#include <stdio.h>
#include "hklogic.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s\n", what); fails++; } } while (0)

/* keyboard hook lParam: repeat 1, scan code, extended flag, key-up flag */
static unsigned long lp(unsigned scan, int ext, int up)
{
    return 1ul | ((unsigned long)scan << 16) | (ext ? 1ul << 24 : 0) | (up ? 0xC0000000ul : 0);
}

int main(void)
{
    int i;
    unsigned long v;

    /* FNTEST logs/1: E0 20 / E0 2E / E0 30 */
    CHECK(hk_scan_action(lp(0x20, 1, 0)) == HK_MUTE, "mute");
    CHECK(hk_scan_action(lp(0x2E, 1, 0)) == HK_VOL_DOWN, "volume down");
    CHECK(hk_scan_action(lp(0x30, 1, 1)) == HK_VOL_UP && hk_key_up(lp(0x30, 1, 1)), "volume up, release");
    CHECK(hk_scan_action(lp(0x20, 0, 0)) == HK_NONE, "plain D is not mute");
    /* without Fn: plain F2 ... F6, and the F key each action stands for */
    CHECK(hk_plain_action(lp(0x3C, 0, 0)) == HK_MUTE && hk_plain_action(lp(0x3E, 0, 0)) == HK_VOL_UP, "plain F2, F4");
    CHECK(hk_plain_action(lp(0x3F, 0, 0)) == HK_BRIGHT_DOWN && hk_plain_action(lp(0x40, 0, 1)) == HK_BRIGHT_UP, "plain F5, F6");
    CHECK(hk_plain_action(lp(0x3B, 0, 0)) == HK_NONE && hk_plain_action(lp(0x41, 0, 0)) == HK_NONE, "F1 and F7 are not ours");
    CHECK(hk_plain_action(lp(0x3C, 1, 0)) == HK_NONE, "an extended key is not F2");
    CHECK(hk_action_fkey(HK_MUTE) == 2 && hk_action_fkey(HK_BRIGHT_UP) == 6 && hk_action_fkey(HK_NONE) == 0, "action -> F key");
    CHECK(hk_scan_action(lp(0x30, 0, 0)) == HK_NONE, "plain B is not volume");
    CHECK(hk_scan_action(lp(0x1C, 1, 0)) == HK_NONE, "keypad Enter");
    CHECK(!hk_key_up(lp(0x2E, 1, 0)), "press is not a release");

    /* FNTEST logs/2: HKDA 85/05 for Fn+F5, 86/06 for Fn+F6 */
    CHECK(hk_ec_action(0x0085) == HK_BRIGHT_DOWN, "Fn+F5");
    CHECK(hk_ec_action(0x0086) == HK_BRIGHT_UP, "Fn+F6");
    CHECK(hk_ec_action(0x0005) == HK_NONE && hk_ec_action(0x0006) == HK_NONE, "releases");
    CHECK(hk_ec_action(0) == HK_NONE, "nothing");

    for (i = 1; i < HK_LEVELS; i++)
        CHECK(hk_lbb[i] > hk_lbb[i - 1], "levels rise");
    CHECK(hk_lbb[0] >= 0x10, "darkest level stays visible");
    CHECK(hk_lbb[HK_LEVEL_BOOT] == 0xE2, "power-on level is the BIOS's E2");
    CHECK(hk_level_near(0xE2) == HK_LEVEL_BOOT, "E2 -> boot level");
    CHECK(hk_level_near(0) == 0 && hk_level_near(0xFF) == HK_LEVELS - 1, "ends");
    CHECK(hk_level_near(0x60) == 3, "60 -> nearest (66)");
    CHECK(hk_level_step(0, HK_BRIGHT_DOWN) == 0, "no lower than 0");
    CHECK(hk_level_step(HK_LEVELS - 1, HK_BRIGHT_UP) == HK_LEVELS - 1, "no higher than top");
    CHECK(hk_level_step(4, HK_BRIGHT_UP) == 5 && hk_level_step(4, HK_BRIGHT_DOWN) == 3, "steps");

    /* volume: 16 steps over 0..FFFF, clamped, reaches both ends */
    CHECK(hk_vol_step(0, 0, 0xFFFF, 1) == 0x1000, "first step up");
    CHECK(hk_vol_step(0xFFF0, 0, 0xFFFF, 1) == 0xFFFF, "clamp at max");
    CHECK(hk_vol_step(0x0800, 0, 0xFFFF, 0) == 0, "clamp at min");
    for (v = 0, i = 0; i < 16; i++)
        v = hk_vol_step(v, 0, 0xFFFF, 1);
    CHECK(v == 0xFFFF, "16 steps reach max");
    CHECK(hk_vol_step(5, 10, 10, 1) == 10, "empty range");
    CHECK(hk_vol_bars(0, 0, 0xFFFF) == 0 && hk_vol_bars(0xFFFF, 0, 0xFFFF) == 16, "bars ends");
    CHECK(hk_vol_bars(0x8000, 0, 0xFFFF) == 8, "bars middle");

    printf(fails ? "HOTKEY TESTS FAILED (%d)\n" : "hotkey tests: ok\n", fails);
    return fails != 0;
}
