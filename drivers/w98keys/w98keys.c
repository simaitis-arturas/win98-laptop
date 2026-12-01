/*
 * w98keys.c - W98KEYS.VXD: the port I/O behind FNKEYS.EXE (Fn keys and
 * brightness) and LAPMGR.EXE (the battery), on a laptop that runs Windows
 * 98 without ACPI. Which embedded controller bytes it may write, the
 * hotkey event and the backlight register are the machine's (machine.h):
 *   - with hotkey reporting switched on, the embedded controller reports
 *     Fn keys as an event (SCI_EVT in its status, taken with query command
 *     84h) with the key in HKDA, instead of plain scan codes;
 *   - LBB, in the graphics chip's PCI configuration space, scales the
 *     backlight (BLC_PWM_CTL combination mode).
 *
 * Every request runs start to finish here (the EC protocol is several port
 * accesses; PCI configuration is two and runs with interrupts off). The VxD
 * installs nothing, so it may be unloaded.
 *
 * Build: clang -target i686-pc-windows-msvc, linked to LE by tools/mkvxd.py.
 */
#include "w98keys_api.h"
#include "machine.h"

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

/* ------------------------------------------------------------ EC */

#define EC_DATA     0x62
#define EC_CMD      0x66
#define EC_OBF      0x01
#define EC_IBF      0x02
#define EC_SCI_EVT  0x20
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

static void ec_flush(void)
{
    if (inb(EC_CMD) & EC_OBF)
        (void)inb(EC_DATA);     /* stale byte */
}

static int ec_read(u8 addr, u8 *v)
{
    ec_flush();
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_CMD, 0x80);
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_DATA, addr);
    if (!ec_wait_obf1())
        return 0;
    *v = inb(EC_DATA);
    return 1;
}

static int ec_write(u8 addr, u8 v)
{
    ec_flush();
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_CMD, 0x81);
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_DATA, addr);
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_DATA, v);
    return ec_wait_ibf0();
}

static int ec_query(u8 *q)
{
    ec_flush();
    if (!ec_wait_ibf0())
        return 0;
    outb(EC_CMD, 0x84);
    if (!ec_wait_obf1())
        return 0;
    *q = inb(EC_DATA);
    return 1;
}

/* ------------------------------------------------------------ PCI */

#define PCI_ADDR(dev, fn, off) (0x80000000ul | ((u32)(dev) << 11) | ((u32)(fn) << 8) | ((off) & 0xFC))
#define LBB_OFF     MACHINE_BL_LBB

static u32 pci_rd32(u32 a)
{
    u32 f = irq_off(), v;
    outl(0xCF8, a);
    v = inl(0xCFC);
    irq_restore(f);
    return v;
}

static int lbb_ok(void)
{
    return pci_rd32(PCI_ADDR(MACHINE_BL_PCI_DEV, MACHINE_BL_PCI_FN, 0)) == MACHINE_BL_PCI_ID;
}

static u8 lbb_get(void)
{
    u32 f = irq_off();
    u8 v;
    outl(0xCF8, PCI_ADDR(MACHINE_BL_PCI_DEV, MACHINE_BL_PCI_FN, LBB_OFF));
    v = inb(0xCFC + (LBB_OFF & 3));
    irq_restore(f);
    return v;
}

static void lbb_set(u8 v)
{
    u32 f = irq_off();
    outl(0xCF8, PCI_ADDR(MACHINE_BL_PCI_DEV, MACHINE_BL_PCI_FN, LBB_OFF));
    outb(0xCFC + (LBB_OFF & 3), v);
    irq_restore(f);
}

/* ------------------------------------------------------------ requests */

static void request(W98KEYS_REQ *r)
{
    u8 v = 0, q = 0;
    r->status = W98KEYS_OK;
    switch (r->op) {
    case W98KEYS_OP_VERSION:
        r->value = W98KEYS_VERSION;
        break;
    case W98KEYS_OP_EC_READ:
        if (r->addr > 0xFF)
            r->status = W98KEYS_REFUSED;
        else if (!ec_read((u8)r->addr, &v))
            r->status = W98KEYS_TIMEOUT;
        r->value = v;
        break;
    case W98KEYS_OP_EC_WRITE:
        if ((r->addr != MACHINE_EC_ENHK && r->addr != MACHINE_EC_ENCR) || r->value > 0xFF)
            r->status = W98KEYS_REFUSED;
        else if (!ec_write((u8)r->addr, (u8)r->value))
            r->status = W98KEYS_TIMEOUT;
        break;
    case W98KEYS_OP_POLL:
        v = inb(EC_CMD);
        r->result = v;
        r->value = 0;
        r->addr = 0;
        if (v == 0xFF || !(v & EC_SCI_EVT))
            break;
        if (!ec_query(&q)) {
            r->status = W98KEYS_TIMEOUT;
            break;
        }
        r->value = q;
        if (q == MACHINE_EC_HOTKEY_EVENT) {
            if (!ec_read(MACHINE_EC_HKDA, &v))
                r->status = W98KEYS_TIMEOUT;
            r->addr = v;
        }
        break;
    case W98KEYS_OP_LBB_GET:
        if (!lbb_ok())
            r->status = W98KEYS_REFUSED;
        else
            r->value = lbb_get();
        break;
    case W98KEYS_OP_LBB_SET:
        if (!lbb_ok() || r->value < MACHINE_BL_MIN || r->value > 0xFF)
            r->status = W98KEYS_REFUSED;
        else {
            lbb_set((u8)r->value);
            r->value = lbb_get();
        }
        break;
    default:
        r->status = W98KEYS_REFUSED;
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

/* returns 0 on success (Win32 error code otherwise) */
u32 __stdcall vxd_ioctl(u32 code, u32 ddb, u32 hdevice, DIOCPARAMS *p)
{
    W98KEYS_REQ r;
    (void)ddb; (void)hdevice;
    switch (code) {
    case 0:                     /* DIOC_GETVERSION / open */
    case 0xFFFFFFFF:            /* DIOC_CLOSEHANDLE */
        return 0;
    case W98KEYS_IOCTL:
        if (p->cbInBuffer < sizeof(r) || p->cbOutBuffer < sizeof(r))
            return 87;          /* ERROR_INVALID_PARAMETER */
        memcpy(&r, p->lpvInBuffer, sizeof(r));
        request(&r);
        memcpy(p->lpvOutBuffer, &r, sizeof(r));
        if (p->lpcbBytesReturned)
            *p->lpcbBytesReturned = sizeof(r);
        return 0;
    }
    return 1;                   /* ERROR_INVALID_FUNCTION */
}

/* ------------------------------------------------- control proc, DDB */

__asm__(
    ".text\n"
    ".globl _W98KEYS_Control\n"
    "_W98KEYS_Control:\n"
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
    ".globl _W98KEYS_DDB\n"
    "_W98KEYS_DDB:\n"
    "\t.long 0\n"                   /* DDB_Next */
    "\t.short 0x0400\n"             /* DDB_SDK_Version */
    "\t.short 0\n"                  /* DDB_Req_Device_Number (undefined) */
    "\t.byte 1, 0\n"                /* version 1.0 */
    "\t.short 0\n"                  /* DDB_Flags */
    "\t.ascii \"W98KEYS \"\n"       /* DDB_Name (8) */
    "\t.long 0x80000000\n"          /* DDB_Init_Order: Undefined_Init_Order */
    "\t.long _W98KEYS_Control\n"    /* DDB_Control_Proc */
    "\t.long 0, 0, 0, 0, 0, 0, 0, 0\n"
    "\t.ascii \"verP\"\n"           /* DDB_Prev 'Prev' */
    "\t.long 0x50\n"                /* DDB_Size */
    "\t.ascii \"1vsR2vsR3vsR\"\n"   /* Rsv1..Rsv3 */
);
