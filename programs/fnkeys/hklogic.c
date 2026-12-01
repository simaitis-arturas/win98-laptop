/* hklogic.c - FNKEYS decisions, without Windows (host-tested) */
#include "hklogic.h"

#define F1_SCAN 0x3B                    /* F1 ... F10: 3Bh ... 44h on every PC keyboard */

const unsigned char hk_lbb[HK_LEVELS] = MACHINE_BL_TABLE;

int hk_scan_action(unsigned long lparam)
{
    unsigned scan = (unsigned)((lparam >> 16) & 0xFF);
    if (!(lparam & (1ul << 24)))        /* not extended: an ordinary key */
        return HK_NONE;
    switch (scan) {
    case MACHINE_SCAN_MUTE: return HK_MUTE;
    case MACHINE_SCAN_VOL_DOWN: return HK_VOL_DOWN;
    case MACHINE_SCAN_VOL_UP: return HK_VOL_UP;
    }
    return HK_NONE;
}

int hk_plain_action(unsigned long lparam)
{
    unsigned scan = (unsigned)((lparam >> 16) & 0xFF);
    if (lparam & (1ul << 24))
        return HK_NONE;
    switch (scan) {
    case F1_SCAN - 1 + MACHINE_FKEY_MUTE: return HK_MUTE;
    case F1_SCAN - 1 + MACHINE_FKEY_VOL_DOWN: return HK_VOL_DOWN;
    case F1_SCAN - 1 + MACHINE_FKEY_VOL_UP: return HK_VOL_UP;
    case F1_SCAN - 1 + MACHINE_FKEY_BRIGHT_DOWN: return HK_BRIGHT_DOWN;
    case F1_SCAN - 1 + MACHINE_FKEY_BRIGHT_UP: return HK_BRIGHT_UP;
    }
    return HK_NONE;
}

int hk_action_fkey(int action)
{
    switch (action) {
    case HK_MUTE: return MACHINE_FKEY_MUTE;
    case HK_VOL_DOWN: return MACHINE_FKEY_VOL_DOWN;
    case HK_VOL_UP: return MACHINE_FKEY_VOL_UP;
    case HK_BRIGHT_DOWN: return MACHINE_FKEY_BRIGHT_DOWN;
    case HK_BRIGHT_UP: return MACHINE_FKEY_BRIGHT_UP;
    }
    return 0;
}

int hk_key_up(unsigned long lparam)
{
    return (lparam & 0x80000000ul) != 0;
}

int hk_ec_action(unsigned hkda)
{
    switch (hkda & 0xFF) {
    case MACHINE_HKDA_BRIGHT_DOWN: return HK_BRIGHT_DOWN;
    case MACHINE_HKDA_BRIGHT_UP: return HK_BRIGHT_UP;
    }
    return HK_NONE;
}

int hk_level_near(unsigned lbb)
{
    int i, best = 0;
    unsigned d, bd = 0x100;
    for (i = 0; i < HK_LEVELS; i++) {
        d = lbb > hk_lbb[i] ? lbb - hk_lbb[i] : hk_lbb[i] - lbb;
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

int hk_level_step(int level, int action)
{
    if (action == HK_BRIGHT_DOWN && level > 0)
        return level - 1;
    if (action == HK_BRIGHT_UP && level < HK_LEVELS - 1)
        return level + 1;
    return level < 0 ? 0 : level >= HK_LEVELS ? HK_LEVELS - 1 : level;
}

unsigned long hk_vol_step(unsigned long cur, unsigned long min, unsigned long max, int up)
{
    unsigned long step;
    if (max <= min)
        return min;
    step = (max - min + 15) / 16;
    if (cur < min)
        cur = min;
    if (cur > max)
        cur = max;
    if (up)
        return max - cur < step ? max : cur + step;
    return cur - min < step ? min : cur - step;
}

unsigned hk_vol_bars(unsigned long cur, unsigned long min, unsigned long max)
{
    if (max <= min || cur <= min)
        return 0;
    if (cur >= max)
        return 16;
    return (unsigned)(((unsigned long long)(cur - min) * 16 + (max - min) / 2) / (max - min));
}
