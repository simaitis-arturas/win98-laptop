/* battery.h - the laptop's battery, from its embedded controller (EC) or
 * from Windows; no Win32 here (host-tested).
 *
 * The EC keeps the battery's state in its memory, where the BIOS's ACPI
 * code reads it; which bytes and bits are the machine's (machine.h:
 * MACHINE_EC_BATD_LO / _HI, _ABST, _RSOC). Windows itself knows the battery
 * only when it runs on ACPI or APM. */
#ifndef BATTERY_H
#define BATTERY_H

struct battery {
    int known;          /* 0: nothing could be read */
    int present;        /* a battery is in */
    int ac;             /* on mains power */
    int charging;
    int percent;        /* 0..100 */
};

/* from the EC's four bytes */
void battery_from_ec(unsigned batd, unsigned abst, unsigned rsoc, struct battery *b);
/* from Windows' own answer (GetSystemPowerStatus: ACLineStatus, BatteryFlag,
 * BatteryLifePercent). known stays 0 if Windows does not know the battery */
void battery_from_windows(unsigned ac_line, unsigned flag, unsigned percent, struct battery *b);
/* "Battery 76%, charging"; at most 63 characters */
void battery_tip(const struct battery *b, char *out);
/* the warnings: 10 and 5 percent while running on the battery. Returns the
 * level to warn about now (10 or 5), or 0; *warned keeps what was said, and
 * is cleared by mains power or a charge above 15 percent */
int battery_warning(const struct battery *b, int *warned);

#endif
