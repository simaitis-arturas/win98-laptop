/*
 * w98probe.c - W98PROBE.VXD: what LAPPROBE.EXE reads on a laptop nobody has
 * written a machine file for yet. Read only:
 *   - physical memory (the BIOS's ACPI and SMBIOS tables, the graphics
 *     chip's registers), mapped with VMM's _MapPhysToLinear;
 *   - PCI configuration space (ports CF8h / CFCh);
 *   - the embedded controller's memory and pending events, by the ACPI
 *     protocol on ports 62h / 66h (commands 80h and 84h). LAPPROBE asks for
 *     those only when the laptop's DSDT declares an embedded controller.
 * It writes nothing to the machine but those commands and the PCI address.
 * It installs nothing, so it may be unloaded.
 *
 * Build: clang -target i686-pc-windows-msvc, linked to LE by tools/mkvxd.py.
 * VMM service numbers: Windows 98 DDK VMM.H (_MapPhysToLinear = 0x6C).
 */
#include "w98probe_api.h"

typedef unsigned char u8;
typedef unsigned long u32;

void *memcpy(void *d, const void *s, unsigned int n)
{
    u8 *p = d;
    const u8 *q = s;
    while (n--)
        *p++ = *q++;
    return d;
}

static inline u8 inb(unsigned short port)
{
    u8 v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void outb(unsigned short port, u8 v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline u32 inl(unsigned short port)
{
    u32 v;
    __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void outl(unsigned short port, u32 v)
{
    __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(port));
}

static inline u32 irq_off(void)
{
    u32 f;
    __asm__ volatile("pushfl\n\tpopl %0\n\tcli" : "=r"(f) : : "memory");
    return f;
}

static inline void irq_restore(u32 f)
{
    __asm__ volatile("pushl %0\n\tpopfl" : : "r"(f) : "memory", "cc");
}

/* ------------------------------------------------------------ memory */

/* _MapPhysToLinear(phys, bytes, 0): a linear address for physical memory, or
 * FFFFFFFFh. C calling convention. The mapping stays until Windows ends. */
static u8 *map_phys(u32 phys, u32 bytes)
{
    u32 r;
    __asm__ volatile("pushl $0\n\t"
                     "pushl %2\n\t"
                     "pushl %1\n\t"
                     "int $0x20\n\t.long 0x0001006C\n\t"
                     "addl $12, %%esp"
                     : "=a"(r) : "r"(phys), "r"(bytes) : "ecx", "edx", "memory", "cc");
    return r == 0xFFFFFFFFul ? 0 : (u8 *)r;
}

/* ------------------------------------------------------------ EC */

#define EC_DATA     0x62
#define EC_CMD      0x66
#define EC_OBF      0x01
#define EC_IBF      0x02
#define EC_SPIN     200000      /* port reads: about 0.2 s */

static int ec_wait_ibf0(void)
{
    u32 i;
    for (i = 0; i < EC_SPIN; i++)
        if (!(inb(EC_CMD) & EC_IBF))
            return 1;
    return 0;
}

static int ec_wait_obf1(void)
{
    u32 i;
    for (i = 0; i < EC_SPIN; i++)
        if (inb(EC_CMD) & EC_OBF)
            return 1;
    return 0;
}

static int ec_command(u8 cmd, int has_addr, u8 addr, u8 *v)
{
    if (inb(EC_CMD) == 0xFF)    /* nothing on the port */
        return 0;
    if (inb(EC_CMD) & EC_OBF)
        (void)inb(EC_DATA);     /* stale byte */
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_CMD, cmd);
    if (has_addr) {
        if (!ec_wait_ibf0())
            return 0;
        outb(EC_DATA, addr);
    }
    if (!ec_wait_obf1())
        return 0;
    *v = inb(EC_DATA);
    return 1;
}

/* ------------------------------------------------------------ requests */

static void request(W98PROBE_REQ *r)
{
    u8 v = 0;
    u32 f;
    r->status = W98PROBE_OK;
    switch (r->op) {
    case W98PROBE_OP_VERSION:
        r->value = W98PROBE_VERSION;
        break;
    case W98PROBE_OP_PHYS_READ: {
        u8 *p;
        if (r->value < 1 || r->value > W98PROBE_DATA || r->addr + r->value < r->addr) {
            r->status = W98PROBE_REFUSED;
            break;
        }
        p = map_phys(r->addr, r->value);
        if (!p) {
            r->status = W98PROBE_NO_MAP;
            break;
        }
        if (!((r->addr | r->value) & 3)) {      /* registers: whole 32-bit reads */
            u32 i;
            for (i = 0; i < r->value; i += 4)
                *(u32 *)(r->data + i) = *(volatile u32 *)(p + i);
        } else
            memcpy(r->data, p, (unsigned int)r->value);
        break;
    }
    case W98PROBE_OP_PCI_READ:
        f = irq_off();
        outl(0xCF8, 0x80000000ul | (r->addr & 0x00FFFFFCul));
        r->value = inl(0xCFC);
        irq_restore(f);
        break;
    case W98PROBE_OP_EC_STATUS:
        r->value = inb(EC_CMD);
        break;
    case W98PROBE_OP_EC_READ:
        if (r->addr > 0xFF)
            r->status = W98PROBE_REFUSED;
        else if (!ec_command(0x80, 1, (u8)r->addr, &v))
            r->status = W98PROBE_TIMEOUT;
        r->value = v;
        break;
    case W98PROBE_OP_EC_QUERY:
        if (!ec_command(0x84, 0, 0, &v))
            r->status = W98PROBE_TIMEOUT;
        r->value = v;
        break;
    default:
        r->status = W98PROBE_REFUSED;
    }
}

/* -------------------------------------------------- DeviceIoControl */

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

/* returns 0 on success (Win32 error code otherwise). The request is worked
 * on in the caller's output buffer: it is too big for the VxD's stack. */
u32 __stdcall vxd_ioctl(u32 code, u32 ddb, u32 hdevice, DIOCPARAMS *p)
{
    W98PROBE_REQ *r;
    (void)ddb; (void)hdevice;
    switch (code) {
    case 0:                     /* DIOC_GETVERSION / open */
    case 0xFFFFFFFF:            /* DIOC_CLOSEHANDLE */
        return 0;
    case W98PROBE_IOCTL:
        if (p->cbInBuffer < sizeof(*r) || p->cbOutBuffer < sizeof(*r))
            return 87;          /* ERROR_INVALID_PARAMETER */
        r = (W98PROBE_REQ *)p->lpvOutBuffer;
        if (p->lpvInBuffer != p->lpvOutBuffer)
            memcpy(r, p->lpvInBuffer, 16);      /* op, addr, value, status */
        request(r);
        if (p->lpcbBytesReturned)
            *p->lpcbBytesReturned = sizeof(*r);
        return 0;
    }
    return 1;                   /* ERROR_INVALID_FUNCTION */
}

/* ------------------------------------------------- control proc, DDB */

__asm__(
    ".text\n"
    ".globl _W98PROBE_Control\n"
    "_W98PROBE_Control:\n"
    "\tcmpl $0x23, %eax\n"          /* W32_DEVICEIOCONTROL */
    "\tjne 1f\n"
    "\tpushl %esi\n"
    "\tpushl %edx\n"
    "\tpushl %ebx\n"
    "\tpushl %ecx\n"
    "\tcall _vxd_ioctl@16\n"
    "\tcmpl $1, %eax\n"
    "\tret\n"
    "1:\tclc\n"                     /* Sys_Dynamic_Device_Init / _Exit and the rest: fine */
    "\tret\n"

    ".data\n"
    ".p2align 2\n"
    ".globl _W98PROBE_DDB\n"
    "_W98PROBE_DDB:\n"
    "\t.long 0\n"                   /* DDB_Next */
    "\t.short 0x0400\n"             /* DDB_SDK_Version */
    "\t.short 0\n"                  /* DDB_Req_Device_Number (undefined) */
    "\t.byte 1, 0\n"                /* version 1.0 */
    "\t.short 0\n"                  /* DDB_Flags */
    "\t.ascii \"W98PROBE\"\n"       /* DDB_Name (8) */
    "\t.long 0x80000000\n"          /* DDB_Init_Order: Undefined_Init_Order */
    "\t.long _W98PROBE_Control\n"   /* DDB_Control_Proc */
    "\t.long 0, 0, 0, 0, 0, 0, 0, 0\n"
    "\t.ascii \"verP\"\n"           /* DDB_Prev 'Prev' */
    "\t.long 0x50\n"                /* DDB_Size */
    "\t.ascii \"1vsR2vsR3vsR\"\n"   /* Rsv1..Rsv3 */
);
