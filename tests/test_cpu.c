/* test_cpu.c - host tests for cpulogic.c */
#include <stdio.h>
#include "cpulogic.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s\n", what); fails++; } } while (0)

int main(void)
{
    struct speeds s;
    struct autostate a = { 1, 0 };
    int i, changed;

    /* Atom N280: 10 x 166 MHz high, 6 x 166 MHz low (example VIDs) */
    cpu_speeds(0x06200A2Eul, 1663000, &s);
    CHECK(s.hfm == 0x0A2E && s.lfm == 0x0620, "pairs");
    CHECK(s.hi_ratio == 10 && s.lo_ratio == 6, "ratios");
    CHECK(s.bus_khz == 166300 && s.ok, "plausible");
    cpu_speeds(0x0A200A2Eul, 1663000, &s);
    CHECK(!s.ok, "low ratio not below high");
    cpu_speeds(0x06200A2Eul, 600000, &s);
    CHECK(!s.ok, "bus too slow");
    cpu_speeds(0x06300A2Eul, 1663000, &s);
    CHECK(!s.ok, "low VID above high VID");
    cpu_speeds(0, 1663000, &s);
    CHECK(!s.ok, "nothing reported");

    CHECK(cpu_cur_ratio(0x0A2E) == 10, "current ratio");
    CHECK(cpu_temp(0x88250000ul) == 90 - 0x25, "temperature");
    CHECK(cpu_temp(0x00250000ul) == -1, "temperature not valid");

    CHECK(cpu_busy(1000, 0, 0, 900) == 100, "busy from halted");
    CHECK(cpu_busy(1000, 0, 0, 1200) == 0, "halted longer than the interval");
    CHECK(cpu_busy(1000, 250, 1, 0) == 250, "busy from MPERF");
    CHECK(cpu_busy(0, 0, 0, 0) == 0, "empty interval");

    /* Auto: high -> low after 3 quiet seconds, straight back up when busy */
    for (i = 0, changed = 0; i < 2; i++)
        changed |= cpu_auto_step(&a, 100);
    CHECK(!changed && a.high, "2 quiet seconds: still high");
    CHECK(cpu_auto_step(&a, 100) && !a.high, "3rd quiet second: low");
    CHECK(!cpu_auto_step(&a, 400) && !a.high, "middle load: stays");
    CHECK(cpu_auto_step(&a, 800) && a.high, "busy: high at once");
    cpu_auto_step(&a, 100);
    cpu_auto_step(&a, 100);
    cpu_auto_step(&a, 400);                 /* interrupts the quiet run */
    cpu_auto_step(&a, 100);
    CHECK(a.high, "quiet run restarted by a busier second");

    printf(fails ? "CPU TESTS FAILED (%d)\n" : "cpu tests: ok\n", fails);
    return fails != 0;
}
