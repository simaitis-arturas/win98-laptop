/*
 * w98cpu.c - W98CPU.VXD: processor power for Windows 98 on the Sony VAIO
 * VPCW11S1E (Intel Atom N280), which runs Windows 98 without ACPI, so nothing
 * ever lowers the processor's speed and nothing may pause it when idle.
 *
 *  - Idle: a Call_When_Idle callback halts the processor (HLT, or MWAIT C2)
 *    until the next interrupt whenever Windows and every VM are idle.
 *  - Clock modulation (IA32_CLOCK_MODULATION), 1..7 eighths. Laptop Manager no longer
 *    offers it (no effect on the VAIO) and only uses it to switch it off.
 *  - Speed: writes IA32_PERF_CTL, but only the processor's own high or low
 *    frequency pair (ratio + voltage) as IA32_PERF_STATUS reports them.
 *  - Readings for LAPMGR.EXE: CPUID, IA32_PERF_STATUS, the digital thermal
 *    sensor, APERF/MPERF.
 *
 * Model-specific registers are only touched on Intel family 6 model 0x1C
 * (Atom N2xx/Z5xx): on anything else the VxD only reports CPUID and halts.
 *
 * The app loads it with CreateFile("\\\\.\\<path>\\W98CPU.VXD"). The idle
 * callback cannot be removed, so the VxD refuses to unload (as W98WIFI).
 *
 * Build: clang -target i686-pc-windows-msvc, linked to LE by tools/mkvxd.py.
 * VMM service numbers: Windows 98 DDK VMM.H (Call_When_Idle = 0x3A).
 */
#include "w98cpu_api.h"

typedef unsigned char u8;
typedef unsigned long u32;
typedef unsigned long long u64;

void *memcpy(void *d, const void *s, unsigned int n)
{
    u8 *dd = (u8 *)d;
    const u8 *ss = (const u8 *)s;
    while (n--) *dd++ = *ss++;
    return d;
}

void *memset(void *d, int c, unsigned int n)
{
    u8 *dd = (u8 *)d;
    while (n--) *dd++ = (u8)c;
    return d;
}

static int memcmp_(const void *a, const void *b, unsigned int n)
{
    const u8 *x = (const u8 *)a, *y = (const u8 *)b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

/* ------------------------------------------------------------ processor */

static void cpuid(u32 leaf, u32 r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

static u64 rdmsr(u32 msr)
{
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((u64)hi << 32) | lo;
}

static void wrmsr(u32 msr, u64 v)
{
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((u32)v), "d"((u32)(v >> 32)) : "memory");
}

static u64 rdtsc(void)
{
    u32 lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

#define MSR_MPERF           0xE7
#define MSR_APERF           0xE8
#define MSR_PERF_STATUS     0x198
#define MSR_PERF_CTL        0x199
#define MSR_CLOCK_MOD       0x19A
#define MSR_THERM_STATUS    0x19C
#define MSR_MISC_ENABLE     0x1A0
#define MISC_EIST           (1ul << 16)
#define MISC_EIST_LOCK      (1ul << 20)

static W98CPU_INFO info;            /* the constant part is filled once */

static void probe(void)
{
    u32 r[4];
    cpuid(0, r);
    info.version = W98CPU_VERSION;
    info.max_leaf = r[0];
    memcpy(info.vendor, &r[1], 4);
    memcpy(info.vendor + 4, &r[3], 4);
    memcpy(info.vendor + 8, &r[2], 4);
    if (info.max_leaf < 1)
        return;
    cpuid(1, r);
    info.cpuid1_eax = r[0];
    info.cpuid1_ecx = r[2];
    info.cpuid1_edx = r[3];
    if (info.max_leaf >= 5) {
        cpuid(5, r);
        memcpy(info.cpuid5, r, sizeof(r));
    }
    if (info.max_leaf >= 6) {
        cpuid(6, r);
        memcpy(info.cpuid6, r, sizeof(r));
    }
    {
        u32 fam = (info.cpuid1_eax >> 8) & 0xF;
        u32 model = ((info.cpuid1_eax >> 4) & 0xF) | ((info.cpuid1_eax >> 12) & 0xF0);
        int intel = !memcmp_(info.vendor, "GenuineIntel", 12);
        if (intel && fam == 6 && model == 0x1C && (info.cpuid1_edx & (1ul << 5)))   /* EDX[5]: MSRs */
            info.flags |= W98CPU_F_ATOM;
    }
    if (info.cpuid1_ecx & (1ul << 7))
        info.flags |= W98CPU_F_EIST;
    if (info.cpuid6[0] & 1)
        info.flags |= W98CPU_F_DTS;
    if (info.cpuid6[2] & 1)
        info.flags |= W98CPU_F_APERF;
    /* MONITOR/MWAIT (CPUID.1:ECX[3]) with C2 sub-states (CPUID.5:EDX[11:8]) */
    if ((info.cpuid1_ecx & (1ul << 3)) && info.max_leaf >= 5 && ((info.cpuid5[3] >> 8) & 0xF))
        info.flags |= W98CPU_F_C2;
    if ((info.flags & W98CPU_F_ATOM) && (info.cpuid1_edx & (1ul << 22)))
        info.flags |= W98CPU_F_THROTTLE;
}

/* the readings, every time the app asks */
static void sample(void)
{
    u64 v = rdtsc();
    info.tsc_lo = (u32)v;
    info.tsc_hi = (u32)(v >> 32);
    if (!(info.flags & W98CPU_F_ATOM))
        return;
    v = rdmsr(MSR_MISC_ENABLE);
    info.misc_enable_lo = (u32)v;
    info.misc_enable_hi = (u32)(v >> 32);
    info.flags &= ~(W98CPU_F_EIST_ENABLED | W98CPU_F_EIST_LOCKED);
    if (v & MISC_EIST)
        info.flags |= W98CPU_F_EIST_ENABLED;
    if (v & MISC_EIST_LOCK)
        info.flags |= W98CPU_F_EIST_LOCKED;
    if (info.cpuid1_edx & (1ul << 22))         /* EDX[22] ACPI: thermal monitor and clock control MSRs */
        info.clock_mod = (u32)rdmsr(MSR_CLOCK_MOD);
    if (info.flags & W98CPU_F_EIST) {
        v = rdmsr(MSR_PERF_STATUS);
        info.perf_status_lo = (u32)v;
        info.perf_status_hi = (u32)(v >> 32);
        info.perf_ctl_lo = (u32)rdmsr(MSR_PERF_CTL);
    }
    if (info.flags & W98CPU_F_DTS)
        info.therm_status = (u32)rdmsr(MSR_THERM_STATUS);
    if (info.flags & W98CPU_F_APERF) {
        v = rdmsr(MSR_MPERF);
        info.mperf_lo = (u32)v;
        info.mperf_hi = (u32)(v >> 32);
        v = rdmsr(MSR_APERF);
        info.aperf_lo = (u32)v;
        info.aperf_hi = (u32)(v >> 32);
    }
}

/* only the processor's own high (bits 44:32) or low (bits 60:48) pair */
static int set_perf(u32 value)
{
    u32 hi = info.perf_status_hi, hfm = hi & 0x1F3F, lfm = (hi >> 16) & 0x1F3F;
    u64 misc;
    if (!(info.flags & W98CPU_F_ATOM) || !(info.flags & W98CPU_F_EIST))
        return 0;
    if ((value != hfm && value != lfm) || !(hfm & 0x3F) || !(lfm & 0x3F) || (lfm >> 8) >= (hfm >> 8))
        return 0;
    misc = rdmsr(MSR_MISC_ENABLE);
    if (!(misc & MISC_EIST)) {
        if (misc & MISC_EIST_LOCK)
            return 0;
        wrmsr(MSR_MISC_ENABLE, misc | MISC_EIST);
    }
    wrmsr(MSR_PERF_CTL, (rdmsr(MSR_PERF_CTL) & ~0xFFFFull) | value);
    return 1;
}

/* clock modulation: 0 off, 1..7 = the processor runs n/8 of the time
 * (IA32_CLOCK_MODULATION: bit 4 enable, bits 3:1 duty) */
static int set_throttle(u32 n)
{
    u64 v;
    if (!(info.flags & W98CPU_F_THROTTLE) || n > 7)
        return 0;
    v = rdmsr(MSR_CLOCK_MOD) & ~0x1Full;
    if (n)
        v |= 0x10 | (n << 1);
    wrmsr(MSR_CLOCK_MOD, v);
    info.throttle = n;
    return 1;
}

/* --------------------------------------------------------------- idle */

static volatile u32 idle_mode = W98CPU_IDLE_HLT;
static volatile u32 monitor_line[16];

/* called by the VMM when Windows and every VM are idle; the asm stub below
 * returns with carry set so the next idle callback still runs. The
 * processor waits for the next interrupt: HLT (C1) or MWAIT with a C-state
 * hint; "sti" right before keeps an interrupt from slipping in between. */
void __stdcall idle_cb(void)
{
    u32 mode = idle_mode, f, hint;
    u64 t0, t1;
    info.idle_calls++;
    if (mode == W98CPU_IDLE_OFF || mode > W98CPU_IDLE_C2)
        return;
    t0 = rdtsc();
    __asm__ volatile("pushfl; popl %0" : "=r"(f) : : "memory");
    if (mode == W98CPU_IDLE_HLT) {
        __asm__ volatile("sti; hlt" : : : "memory");
    } else {
        hint = 0x10;                            /* C2 */
        __asm__ volatile("monitor" : : "a"(monitor_line), "c"(0), "d"(0) : "memory");
        __asm__ volatile("sti; mwait" : : "a"(hint), "c"(0) : "memory");
    }
    t1 = rdtsc();
    __asm__ volatile("pushl %0; popfl" : : "r"(f) : "memory", "cc");
    info.idle_halts++;
    info.idle_waits[mode]++;
    info.halted_kc += (u32)((t1 - t0) >> 10);
}

static int idle_allowed(u32 mode)
{
    return mode == W98CPU_IDLE_OFF || mode == W98CPU_IDLE_HLT ||
           (mode == W98CPU_IDLE_C2 && (info.flags & W98CPU_F_C2));
}

/* -------------------------------------------------- init + DeviceIoControl */

u32 __stdcall vxd_init(void)
{
    u8 cf;
    probe();
    __asm__ volatile("movl $_W98CPU_Idle, %%esi\n\t"
                     "int $0x20\n\t.long 0x0001003A\n\t"     /* VMMCall Call_When_Idle */
                     "setc %0"
                     : "=m"(cf) : : "eax", "ebx", "ecx", "edx", "esi", "edi", "memory", "cc");
    if (!cf)
        info.flags |= W98CPU_F_IDLE_HOOKED;
    return 1;
}

typedef struct {
    u32 Internal1, VMHandle, Internal2, dwIoControlCode;
    u8 *lpvInBuffer;
    u32 cbInBuffer;
    u8 *lpvOutBuffer;
    u32 cbOutBuffer;
    u32 *lpcbBytesReturned;
    void *lpoOverlapped;
    u32 hDevice, tagProcess;
} DIOCPARAMS;

/* returns 0 on success (Win32 error code otherwise) */
u32 __stdcall vxd_ioctl(u32 code, u32 ddb, u32 hdevice, DIOCPARAMS *p)
{
    u32 returned = 0;
    (void)ddb; (void)hdevice;
    switch (code) {
    case 0:                     /* DIOC_GETVERSION / open */
    case 0xFFFFFFFF:            /* DIOC_CLOSEHANDLE */
        return 0;
    case W98CPU_IOCTL_INFO:
        sample();
        info.idle_mode = idle_mode;
        if (p->cbOutBuffer < sizeof(info))
            return 122;         /* ERROR_INSUFFICIENT_BUFFER */
        memcpy(p->lpvOutBuffer, &info, sizeof(info));
        returned = sizeof(info);
        break;
    case W98CPU_IOCTL_SET: {
        W98CPU_SET s;
        if (p->cbInBuffer < sizeof(s))
            return 87;          /* ERROR_INVALID_PARAMETER */
        memcpy(&s, p->lpvInBuffer, sizeof(s));
        info.sets++;
        if (s.what == W98CPU_SET_IDLE && idle_allowed(s.value))
            idle_mode = s.value;
        else if (s.what == W98CPU_SET_THROTTLE) {
            if (!set_throttle(s.value)) {
                info.set_refused++;
                return 87;
            }
        } else if (s.what == W98CPU_SET_PERF) {
            sample();
            if (!set_perf(s.value)) {
                info.set_refused++;
                return 87;
            }
        } else {
            info.set_refused++;
            return 87;
        }
        break;
    }
    default:
        return 1;               /* ERROR_INVALID_FUNCTION */
    }
    if (p->lpcbBytesReturned)
        *p->lpcbBytesReturned = returned;
    return 0;
}

/* ------------------------------------------- idle stub, control proc, DDB */

__asm__(
    ".text\n"
    ".globl _W98CPU_Idle\n"
    "_W98CPU_Idle:\n"               /* EBX = system VM, EBP = client regs */
    "\tpushl %ebp\n"
    "\tcall _idle_cb@0\n"
    "\tpopl %ebp\n"
    "\tstc\n"                       /* carry set: call the next idle callback */
    "\tret\n"

    ".globl _W98CPU_Control\n"
    "_W98CPU_Control:\n"
    "\tcmpl $0x23, %eax\n"          /* W32_DEVICEIOCONTROL */
    "\tjne 1f\n"
    "\tpushl %esi\n"
    "\tpushl %edx\n"
    "\tpushl %ebx\n"
    "\tpushl %ecx\n"
    "\tcall _vxd_ioctl@16\n"
    "\tcmpl $1, %eax\n"
    "\tret\n"
    "1:\tcmpl $0x1b, %eax\n"        /* Sys_Dynamic_Device_Init */
    "\tjne 2f\n"
    "\tcall _vxd_init@0\n"
    "\tcmpl $1, %eax\n"             /* 1 -> CF clear (success) */
    "\tret\n"
    "2:\tcmpl $0x1c, %eax\n"        /* Sys_Dynamic_Device_Exit: refuse (idle callback stays) */
    "\tjne 3f\n"
    "\tstc\n"
    "\tret\n"
    "3:\tclc\n"
    "\tret\n"

    ".data\n"
    ".p2align 2\n"
    ".globl _W98CPU_DDB\n"
    "_W98CPU_DDB:\n"
    "\t.long 0\n"                   /* DDB_Next */
    "\t.short 0x0400\n"             /* DDB_SDK_Version */
    "\t.short 0\n"                  /* DDB_Req_Device_Number (undefined) */
    "\t.byte 1, 0\n"                /* version 1.0 */
    "\t.short 0\n"                  /* DDB_Flags */
    "\t.ascii \"W98CPU  \"\n"       /* DDB_Name (8) */
    "\t.long 0x80000000\n"          /* DDB_Init_Order: Undefined_Init_Order */
    "\t.long _W98CPU_Control\n"     /* DDB_Control_Proc */
    "\t.long 0, 0, 0, 0, 0, 0, 0, 0\n"
    "\t.ascii \"verP\"\n"           /* DDB_Prev 'Prev' */
    "\t.long 0x50\n"                /* DDB_Size */
    "\t.ascii \"1vsR2vsR3vsR\"\n"   /* Rsv1..Rsv3 */
);
