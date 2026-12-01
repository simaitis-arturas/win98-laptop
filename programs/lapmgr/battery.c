/* battery.c - see battery.h */
#include "battery.h"
#include "machine.h"

void battery_from_ec(unsigned batd, unsigned abst, unsigned rsoc, struct battery *b)
{
    b->known = 1;
    b->present = (batd & MACHINE_BATD_PRESENT) != 0;
    b->ac = (batd & MACHINE_BATD_AC) != 0;
    b->percent = b->present ? (rsoc > 100 ? 100 : (int)rsoc) : 0;
    /* as the DSDT's UPBS: "being charged" counts until the battery is full */
    b->charging = b->present && b->ac && (abst & MACHINE_ABST_CHARGING) && b->percent < 100;
}

void battery_from_windows(unsigned ac_line, unsigned flag, unsigned percent, struct battery *b)
{
    b->known = 0;
    if (percent > 100 && !(flag & 0x80))    /* 255: unknown; flag 80h: no battery */
        return;
    if (flag == 255 || ac_line > 1)
        return;
    b->known = 1;
    b->present = !(flag & 0x80);
    b->ac = ac_line == 1;
    b->percent = b->present ? (int)percent : 0;
    b->charging = b->present && (flag & 0x08) != 0;
}

static char *put(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = 0;
    return p;
}

static char *put_n(char *p, int n)
{
    if (n >= 100)
        *p++ = (char)('0' + n / 100);
    if (n >= 10)
        *p++ = (char)('0' + n / 10 % 10);
    *p++ = (char)('0' + n % 10);
    *p = 0;
    return p;
}

void battery_tip(const struct battery *b, char *out)
{
    char *p = out;
    if (!b->known) {
        put(p, "Battery: not known");
        return;
    }
    if (!b->present) {
        put(p, b->ac ? "No battery, on mains power" : "No battery");
        return;
    }
    p = put(p, "Battery ");
    p = put_n(p, b->percent);
    p = put(p, "%");
    if (b->charging)
        put(p, ", charging");
    else if (b->ac)
        put(p, b->percent >= 100 ? ", full, on mains power" : ", on mains power");
}

int battery_warning(const struct battery *b, int *warned)
{
    if (!b->known || !b->present || b->ac || b->percent > 15) {
        *warned = 0;
        return 0;
    }
    if (b->percent <= 5 && *warned != 5) {
        *warned = 5;
        return 5;
    }
    if (b->percent <= 10 && *warned == 0) {
        *warned = 10;
        return 10;
    }
    return 0;
}
