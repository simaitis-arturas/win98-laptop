/* test_battery.c - the battery's state from the EC's bytes and from Windows */
#include <stdio.h>
#include <string.h>
#include "battery.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static const char *tip(unsigned batd, unsigned abst, unsigned rsoc)
{
    static char t[64];
    struct battery b;
    battery_from_ec(batd, abst, rsoc, &b);
    battery_tip(&b, t);
    return t;
}

int main(void)
{
    struct battery b;
    char t[64];
    int warned = 0;

    /* as the EC's memory was on the VAIO without a battery, on mains: BATD 00F0h, the rest 0 */
    battery_from_ec(0x00F0, 0, 0, &b);
    CHECK(b.known && !b.present && b.ac && !b.charging && b.percent == 0);
    CHECK(!strcmp(tip(0x00F0, 0, 0), "No battery, on mains power"));
    CHECK(!strcmp(tip(0x0000, 0, 0), "No battery"));
    /* a battery, on mains */
    CHECK(!strcmp(tip(0x00C1, 1, 76), "Battery 76%, charging"));
    CHECK(!strcmp(tip(0x00C1, 1, 100), "Battery 100%, full, on mains power"));
    CHECK(!strcmp(tip(0x00C1, 0, 97), "Battery 97%, on mains power"));
    /* on the battery; "charging" cannot be without mains */
    CHECK(!strcmp(tip(0x0001, 1, 42), "Battery 42%"));
    CHECK(!strcmp(tip(0x0001, 0, 5), "Battery 5%"));
    CHECK(!strcmp(tip(0x0001, 0, 0), "Battery 0%"));
    CHECK(!strcmp(tip(0x0001, 0, 250), "Battery 100%"));

    /* Windows: knows nothing (255), then with ACPI */
    battery_from_windows(255, 255, 255, &b);
    CHECK(!b.known);
    battery_from_windows(1, 0, 255, &b);
    CHECK(!b.known);
    battery_tip(&b, t);
    CHECK(!strcmp(t, "Battery: not known"));
    battery_from_windows(1, 0x08, 60, &b);
    CHECK(b.known && b.present && b.ac && b.charging && b.percent == 60);
    battery_from_windows(0, 0x02, 30, &b);
    CHECK(b.known && b.present && !b.ac && !b.charging && b.percent == 30);
    battery_from_windows(1, 0x80, 255, &b);
    CHECK(b.known && !b.present && b.ac);

    /* the warnings: once at 10, once at 5, again after a charge */
    battery_from_ec(0x0001, 0, 16, &b); CHECK(battery_warning(&b, &warned) == 0);
    battery_from_ec(0x0001, 0, 10, &b); CHECK(battery_warning(&b, &warned) == 10);
    battery_from_ec(0x0001, 0, 9, &b);  CHECK(battery_warning(&b, &warned) == 0);
    battery_from_ec(0x0001, 0, 5, &b);  CHECK(battery_warning(&b, &warned) == 5);
    battery_from_ec(0x0001, 0, 4, &b);  CHECK(battery_warning(&b, &warned) == 0);
    battery_from_ec(0x00C1, 1, 4, &b);  CHECK(battery_warning(&b, &warned) == 0 && warned == 0);
    battery_from_ec(0x0001, 0, 4, &b);  CHECK(battery_warning(&b, &warned) == 5);
    battery_from_ec(0x00F0, 0, 0, &b);  CHECK(battery_warning(&b, &warned) == 0);

    if (failures)
        printf("%d FAILED\n", failures);
    else
        printf("battery tests: ok\n");
    return failures != 0;
}
