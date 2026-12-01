/*
 * w98cpu_api.h - interface between W98CPU.VXD and LAPMGR.EXE (DeviceIoControl).
 *
 * The VxD reads the processor's identity, speed range and temperature,
 * pauses the processor (HLT) when Windows is idle, and switches between the
 * two speeds the processor itself reports (Enhanced SpeedStep high and low
 * frequency modes). Model-specific registers are only touched on the Intel
 * Atom N2xx (family 6, model 0x1C) it was written for.
 */
#ifndef W98CPU_API_H
#define W98CPU_API_H

#define W98CPU_VERSION          2   /* 2: MWAIT C2 idle, clock modulation */

#define W98CPU_IOCTL_INFO       1   /* out: W98CPU_INFO */
#define W98CPU_IOCTL_SET        2   /* in: W98CPU_SET */

/* W98CPU_INFO.flags */
#define W98CPU_F_ATOM           0x01    /* Intel family 6 model 0x1C: MSRs are read */
#define W98CPU_F_EIST           0x02    /* CPUID.1:ECX[7] Enhanced SpeedStep */
#define W98CPU_F_DTS            0x04    /* CPUID.6:EAX[0] digital thermal sensor */
#define W98CPU_F_APERF          0x08    /* CPUID.6:ECX[0] APERF/MPERF */
#define W98CPU_F_IDLE_HOOKED    0x10    /* Call_When_Idle installed */
#define W98CPU_F_EIST_ENABLED   0x20    /* IA32_MISC_ENABLE[16] */
#define W98CPU_F_EIST_LOCKED    0x40    /* IA32_MISC_ENABLE[20] */
#define W98CPU_F_C2             0x80    /* MONITOR/MWAIT with C2 sub-states (hint 0x10) */
#define W98CPU_F_THROTTLE       0x200   /* IA32_CLOCK_MODULATION (CPUID.1:EDX[22]) */

typedef struct {
    unsigned long version, flags;
    char vendor[12];
    unsigned long max_leaf, cpuid1_eax, cpuid1_ecx, cpuid1_edx;
    unsigned long cpuid5[4], cpuid6[4];
    unsigned long perf_status_lo, perf_status_hi;   /* MSR 0x198 */
    unsigned long perf_ctl_lo;                      /* MSR 0x199 */
    unsigned long misc_enable_lo, misc_enable_hi;   /* MSR 0x1A0 */
    unsigned long therm_status;                     /* MSR 0x19C */
    unsigned long clock_mod;                        /* MSR 0x19A */
    unsigned long tsc_lo, tsc_hi;
    unsigned long mperf_lo, mperf_hi, aperf_lo, aperf_hi;
    unsigned long idle_calls;       /* idle callbacks */
    unsigned long idle_halts;       /* of them halted */
    unsigned long halted_kc;        /* TSC/1024 spent halted (wraps) */
    unsigned long idle_mode;        /* W98CPU_IDLE_* */
    unsigned long sets, set_refused;
    /* version 2 */
    unsigned long idle_waits[3];    /* idle callbacks that waited, per W98CPU_IDLE_* */
    unsigned long throttle;         /* 0 off, 1..7 = runs n/8 of the time */
} W98CPU_INFO;

/* a version 1 VxD returns this much */
#define W98CPU_INFO_V1_SIZE ((unsigned long)&((W98CPU_INFO *)0)->idle_waits)

#define W98CPU_SET_IDLE         1   /* value: W98CPU_IDLE_* */
#define W98CPU_SET_PERF         2   /* value: (ratio << 8) | VID, must be the
                                       processor's own high or low pair */
#define W98CPU_SET_THROTTLE     3   /* value: 0 off, 1..7 = n/8 duty (12.5 % steps) */
#define W98CPU_IDLE_OFF         0
#define W98CPU_IDLE_HLT         1   /* C1 */
#define W98CPU_IDLE_C2          2   /* MWAIT C2: caches still snooped. Deeper states
                                       (C4) are deliberately not offered: without ACPI
                                       nothing guarantees bus masters wake the processor */

typedef struct {
    unsigned long what, value;
} W98CPU_SET;

#endif
