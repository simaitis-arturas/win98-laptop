/*
 * lapdos.c - LAPDOS.COM: the laptop probe for plain DOS. Reads what a
 * machine file for a new laptop is worked out from and writes it into the
 * current folder:
 *
 *   LAPDOS.TXT     the report
 *   <table>.BIN    the BIOS's ACPI tables (DSDT.BIN for iasl -d)
 *
 * In the report: the model (SMBIOS), the ACPI tables, PCI configuration of
 * the host bridge, the graphics chip and the LPC bridge, the graphics
 * chip's backlight registers, Samsung's BIOS call signature if there is
 * one, and the embedded controller's 256 bytes (read once, and only when
 * the DSDT declares one). Then it shows and logs the scan code of every key
 * until Esc: the embedded controller is not touched in that part.
 *
 *   LAPDOS          all of it
 *   LAPDOS /K       the keys only
 *   LAPDOS /N       all but the embedded controller
 *   LAPDOS /S       Samsung's BIOS calls: what each "get" answers  (LAPSABI.TXT)
 *   LAPDOS /B n     Samsung's BIOS call "set brightness" to n, 0-8 (LAPBRI.TXT);
 *                   the one thing here that changes anything
 *
 * It runs in DOS because under Windows 98 (LAPPROBE.EXE) the computer froze
 * when Fn keys were pressed. Start the computer with F8, "Command prompt
 * only", or "Restart in MS-DOS mode".
 *
 * Real mode, one 64 KB segment (a .COM file). Memory above 1 MB is read with
 * the BIOS's block move (INT 15h, AH=87h), which HIMEM.SYS and EMM386 carry.
 *
 * Build: gcc -m16 (i686-w64-mingw32-gcc), linked flat at 100h: build.sh.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

__asm__(".code16gcc\n"
        ".section .start,\"x\"\n"
        ".globl _start\n"
        "_start:\n"
        "\tmovzwl %sp, %esp\n"          /* gcc -m16 addresses the stack with 32-bit registers */
        "\txorl %ebp, %ebp\n"
        "\tcld\n"
        "\tmovw $_bss_start, %di\n"    /* DOS does not clear what lies beyond the file */
        "\tmovw $_bss_end, %cx\n"
        "\tsubw %di, %cx\n"
        "\txorb %al, %al\n"
        "\trep stosb\n"
        "\tcalll _dos_main\n"
        "\tmovb $0x4C, %ah\n"
        "\tint $0x21\n"
        ".text\n");

/* ------------------------------------------------------------ ports */

static inline u8 inb(u16 port) { u8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outb(u16 port, u8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static inline u32 inl(u16 port) { u32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static inline void outl(u16 port, u32 v) { __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(port)); }

/* ------------------------------------------------------------ DOS */

static u16 our_seg(void) { u16 s; __asm__ volatile("movw %%ds, %0" : "=r"(s)); return s; }

static int dos_create(const char *name)
{
    u16 ax, cf;
    __asm__ volatile("int $0x21\n\tsbbw %%cx, %%cx" : "=a"(ax), "=c"(cf) : "a"(0x3C00), "c"(0), "d"(name) : "cc", "memory");
    return cf ? -1 : ax;
}

static void dos_write(int h, const void *p, u16 n)
{
    u16 ax;
    __asm__ volatile("int $0x21" : "=a"(ax) : "a"(0x4000), "b"(h), "c"(n), "d"(p) : "cc", "memory");
}

static void dos_commit(int h)           /* to the disk now: the next key may be the last */
{
    u16 ax;
    __asm__ volatile("int $0x21" : "=a"(ax) : "a"(0x6800), "b"(h) : "cc", "memory");
}

static void dos_close(int h)
{
    u16 ax;
    __asm__ volatile("int $0x21" : "=a"(ax) : "a"(0x3E00), "b"(h) : "cc", "memory");
}

static void *dos_getvect(u8 n, u16 *seg)
{
    u16 bx, es;
    __asm__ volatile("pushw %%es\n\tint $0x21\n\tmovw %%es, %%cx\n\tpopw %%es"
                     : "=b"(bx), "=c"(es) : "a"(0x3500 | n) : "cc", "memory");
    *seg = es;
    return (void *)(u32)bx;
}

static void dos_setvect(u8 n, u16 seg, void *off)
{
    u16 ax;
    __asm__ volatile("pushw %%ds\n\tmovw %%cx, %%ds\n\tint $0x21\n\tpopw %%ds"
                     : "=a"(ax) : "a"(0x2500 | n), "c"(seg), "d"(off) : "cc", "memory");
}

/* ------------------------------------------------------------ output */

static int report = -1;
static char line[160];
static u16 line_n;

static void flush_line(void)
{
    if (!line_n)
        return;
    dos_write(1, line, line_n);         /* the screen */
    if (report >= 0)
        dos_write(report, line, line_n);
    line_n = 0;
}

static void ch(char c)
{
    if (line_n >= sizeof(line))
        flush_line();
    line[line_n++] = c;
    if (c == '\n')
        flush_line();
}

static void str(const char *s) { while (*s) ch(*s++); }
static void nl(void) { ch('\r'); ch('\n'); }

static void hex(u32 v, int digits)
{
    while (digits--)
        ch("0123456789ABCDEF"[(v >> (4 * digits)) & 15]);
}

static void dec(u32 v)
{
    char b[12];
    int n = 0;
    do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n)
        ch(b[--n]);
}

static void hex_block(const u8 *p, u16 len, u32 base)
{
    u16 i;
    for (i = 0; i < len; i++) {
        if (!(i & 15)) { str("  "); hex(base + i, 4); ch(':'); }
        ch(' '); hex(p[i], 2);
        if ((i & 15) == 15 || i == len - 1)
            nl();
    }
}

static int same(const u8 *a, const char *b, u16 n)
{
    while (n--)
        if (*a++ != (u8)*b++)
            return 0;
    return 1;
}

static u32 rd32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8 *p) { return (u16)(p[0] | p[1] << 8); }

/* ------------------------------------------------------------ memory */

#define CHUNK 4096
static u8 buf[CHUNK + 16];

/* any physical memory into ours: the BIOS's block move */
static int phys_read(u32 addr, void *dst, u16 len)
{
    static u8 gdt[48];
    u32 to = ((u32)our_seg() << 4) + (u32)dst;
    u16 ax, cf, i;
    for (i = 0; i < 48; i++)
        gdt[i] = 0;
    gdt[16] = 0xFF; gdt[17] = 0xFF;                     /* source: limit, base, data segment */
    gdt[18] = (u8)addr; gdt[19] = (u8)(addr >> 8); gdt[20] = (u8)(addr >> 16);
    gdt[21] = 0x93; gdt[23] = (u8)(addr >> 24);
    gdt[24] = 0xFF; gdt[25] = 0xFF;                     /* destination */
    gdt[26] = (u8)to; gdt[27] = (u8)(to >> 8); gdt[28] = (u8)(to >> 16);
    gdt[29] = 0x93; gdt[31] = (u8)(to >> 24);
    __asm__ volatile("pushw %%es\n\tpushw %%ds\n\tpopw %%es\n\tint $0x15\n\tsbbw %%cx, %%cx\n\tpopw %%es"
                     : "=a"(ax), "=c"(cf) : "a"(0x8700), "c"((u16)((len + 1) / 2)), "S"(gdt) : "cc", "memory");
    return !cf;
}

/* a signature in physical memory [from, to), at multiples of step: its address, or 0 */
static u32 find(u32 from, u32 to, const char *sig, u16 n, u16 step)
{
    u32 a;
    u16 i;
    for (a = from; a < to; a += CHUNK) {
        if (!phys_read(a, buf, CHUNK + 16))
            return 0;
        for (i = 0; i < CHUNK && a + i + n <= to; i += step)
            if (same(buf + i, sig, n))
                return a + i;
    }
    return 0;
}

/* ------------------------------------------------------------ SMBIOS */

static void smbios(void)
{
    static u8 t[6144];
    u32 e, addr;
    u16 len, at = 0;
    str("\r\n[SMBIOS]\r\n");
    e = find(0xF0000, 0x100000, "_SM_", 4, 16);
    if (!e || !phys_read(e, buf, 32)) {
        str("  no _SM_ entry point\r\n");
        return;
    }
    len = rd16(buf + 0x16);
    addr = rd32(buf + 0x18);
    str("  table at "); hex(addr, 8); str(", "); dec(len); str(" bytes\r\n");
    if (len > sizeof(t) - 2)
        len = sizeof(t) - 2;
    if (!phys_read(addr, t, len)) {
        str("  the table could not be read\r\n");
        return;
    }
    t[len] = t[len + 1] = 0;
    while (at + 4 <= len) {
        u16 type = t[at], flen = t[at + 1], s = at + flen, n = 1;
        if (flen < 4 || s + 2 > len || type == 127)
            break;
        if (!t[s] && !t[s + 1])
            at = s + 2;
        else {
            while (s < len && t[s]) {
                if (type <= 3) {        /* BIOS, system, board, chassis */
                    str("  type "); dec(type); str(" string "); dec(n); str(": "); str((char *)t + s); nl();
                }
                while (s < len && t[s])
                    s++;
                s++;
                n++;
            }
            at = s + 1;
        }
    }
}

/* ------------------------------------------------------------ ACPI */

static int ec_there;

/* one table: its line in the report, and the table itself as a file. For the
 * DSDT, whether it declares an embedded controller (PNP0C09: 41 D0 0C 09). */
static u32 table(u32 addr, const char *want, int nth, u8 *head)
{
    char name[13];
    u8 h[36];
    u32 len, done;
    int f, i, k = 0;
    u8 tail[3] = { 0, 0, 0 };
    if (!phys_read(addr, h, 36)) {
        str("  "); hex(addr, 8); str(": could not be read\r\n");
        return 0;
    }
    len = rd32(h + 4);
    if (want && !same(h, want, 4))
        return 0;
    for (i = 0; i < 4; i++)
        name[k++] = (h[i] >= 'A' && h[i] <= 'Z') || (h[i] >= '0' && h[i] <= '9') ? (char)h[i] : '_';
    if (nth)
        name[k++] = (char)('1' + nth);
    name[k++] = '.'; name[k++] = 'B'; name[k++] = 'I'; name[k++] = 'N'; name[k] = 0;
    str("  "); for (i = 0; i < 4; i++) ch((char)h[i]);
    str(" at "); hex(addr, 8); str(", "); dec(len); str(" bytes, rev "); dec(h[8]); str(", OEM \"");
    for (i = 10; i < 16; i++) ch((char)h[i]);
    str("\" \"");
    for (i = 16; i < 24; i++) ch((char)h[i]);
    str("\" -> "); str(name); nl();
    if (len < 36 || len > 0x100000ul)
        return 0;
    if (head)
        for (i = 0; i < 36; i++)
            head[i] = h[i];
    f = dos_create(name);
    for (done = 0; done < len; done += CHUNK) {
        u16 n = len - done > CHUNK ? CHUNK : (u16)(len - done), j;
        if (!phys_read(addr + done, buf + 3, n))
            break;
        buf[0] = tail[0]; buf[1] = tail[1]; buf[2] = tail[2];   /* an id across two chunks */
        if (same(h, "DSDT", 4))
            for (j = 0; j < n; j++)
                if (buf[j] == 0x41 && buf[j + 1] == 0xD0 && buf[j + 2] == 0x0C && buf[j + 3] == 0x09)
                    ec_there = 1;
        if (n >= 3) { tail[0] = buf[n]; tail[1] = buf[n + 1]; tail[2] = buf[n + 2]; }
        if (f >= 0)
            dos_write(f, buf + 3, n);
    }
    if (f >= 0)
        dos_close(f);
    return len;
}

static void acpi(void)
{
    static u8 rsdt[36 + 4 * 32];
    u8 w[2], fadt[120];
    u32 rsdp = 0, ra, len;
    u16 i, n;
    int ssdt = 0;
    str("\r\n[ACPI]\r\n");
    if (phys_read(0x40E, w, 2) && rd16(w))
        rsdp = find((u32)rd16(w) << 4, ((u32)rd16(w) << 4) + 1024, "RSD PTR ", 8, 16);
    if (!rsdp)
        rsdp = find(0xE0000, 0x100000, "RSD PTR ", 8, 16);
    if (!rsdp || !phys_read(rsdp, buf, 24)) {
        str("  no RSD PTR: this BIOS has no ACPI tables\r\n");
        return;
    }
    ra = rd32(buf + 16);
    str("  RSDP at "); hex(rsdp, 8); str(", revision "); dec(buf[15]); nl();
    len = table(ra, 0, 0, 0);
    if (!len || !phys_read(ra, rsdt, len > sizeof(rsdt) ? sizeof(rsdt) : (u16)len))
        return;
    n = (u16)((len - 36) / 4);
    if (n > 32)
        n = 32;
    for (i = 0; i < n; i++) {
        u32 a = rd32(rsdt + 36 + 4 * i);
        u8 h[4];
        if (!phys_read(a, h, 4))
            continue;
        if (same(h, "SSDT", 4))
            table(a, 0, ssdt++, 0);
        else
            table(a, 0, 0, 0);
        if (same(h, "FACP", 4) && phys_read(a, fadt, 120)) {
            str("    SMI_CMD port "); hex(rd32(fadt + 48), 4); str(", ACPI_ENABLE "); hex(fadt[52], 2);
            str(", ACPI_DISABLE "); hex(fadt[53], 2); str(", PM1a_EVT "); hex(rd32(fadt + 56), 4);
            str(", PM1a_CNT "); hex(rd32(fadt + 64), 4); str(", GPE0 "); hex(rd32(fadt + 80), 4); nl();
            table(rd32(fadt + 40), "DSDT", 0, 0);
        }
    }
    str("  DSDT declares an embedded controller (PNP0C09): "); str(ec_there ? "yes" : "no"); nl();
}

/* ------------------------------------------------------------ PCI */

static u32 pci_rd(u8 dev, u8 fn, u8 off)
{
    outl(0xCF8, 0x80000000ul | (u32)dev << 11 | (u32)fn << 8 | (off & 0xFC));
    return inl(0xCFC);
}

static void pci_dump(u8 dev, u8 fn, const char *what)
{
    static u8 c[256];
    u16 i;
    u32 v = pci_rd(dev, fn, 0);
    str("\r\n[PCI 00:"); hex(dev, 2); ch('.'); dec(fn); ch(' '); str(what); str("] id ");
    hex(v & 0xFFFF, 4); ch(':'); hex(v >> 16, 4); nl();
    if ((v & 0xFFFF) == 0xFFFF)
        return;
    for (i = 0; i < 256; i += 4) {
        v = pci_rd(dev, fn, (u8)i);
        c[i] = (u8)v; c[i + 1] = (u8)(v >> 8); c[i + 2] = (u8)(v >> 16); c[i + 3] = (u8)(v >> 24);
    }
    hex_block(c, 256, 0);
}

/* the graphics chip's backlight and panel power registers (Intel, MMIO in BAR0) */
static void backlight(void)
{
    u32 id = pci_rd(2, 0, 0), bar = pci_rd(2, 0, 0x10) & 0xFFFFFFF0ul;
    str("\r\n[Backlight]\r\n");
    if ((id & 0xFFFF) != 0x8086 || !bar || bar == 0xFFFFFFF0ul) {
        str("  no Intel graphics chip at 00:02.0\r\n");
        return;
    }
    str("  graphics "); hex(id & 0xFFFF, 4); ch(':'); hex(id >> 16, 4); str(", registers at "); hex(bar, 8);
    str(", LBB (config F4h) "); hex(pci_rd(2, 0, 0xF4) & 0xFF, 2); nl();
    if (!phys_read(bar + 0x61200, buf, 0x70)) {
        str("  the registers could not be read\r\n");
        return;
    }
    str("  PP_STATUS "); hex(rd32(buf), 8); str("  PP_CONTROL "); hex(rd32(buf + 4), 8); nl();
    str("  BLC_PWM_CTL2 "); hex(rd32(buf + 0x50), 8); str("  BLC_PWM_CTL "); hex(rd32(buf + 0x54), 8);
    str("  BLC_HIST_CTL "); hex(rd32(buf + 0x60), 8); nl();
}

/* Samsung's BIOS interface (SABI), as Linux's samsung-laptop driver finds it */
static void sabi(void)
{
    static const char *const sig[] = { "SECLINUX", "SwSmi@", "SMI@", "SECWIN", 0 };
    int k, found = 0;
    str("\r\n[Samsung BIOS interface]\r\n");
    for (k = 0; sig[k]; k++) {
        u16 n = 0;
        u32 a;
        while (sig[k][n])
            n++;
        a = find(0xF0000, 0x100000, sig[k], n, 1);
        if (a && phys_read(a, buf, 64)) {
            str("  \""); str(sig[k]); str("\" at "); hex(a, 8); str(":\r\n");
            hex_block(buf, 64, a & 0xFFFF);
            found = 1;
        }
    }
    if (!found)
        str("  no signature in F0000h-FFFFFh\r\n");
}

/* ---- calling it. The interface's facts are those Linux's samsung-laptop
 * driver documents for the "SwSmi@" kind: after the signature come the SMI
 * port and three command bytes (call, open the data area, close it) and the
 * far address of the data area; there go a magic word, the command, a
 * completion byte (AAh when done) and eleven data bytes. */
#define SABI_MAIN       0x5843
#define SABI_DONE       0xAA

static u8 peekb(u16 seg, u16 off)
{
    u8 v;
    __asm__ volatile("pushw %%es\n\tmovw %1, %%es\n\tmovb %%es:(%%bx), %0\n\tpopw %%es"
                     : "=q"(v) : "r"(seg), "b"(off));
    return v;
}

static void pokeb(u16 seg, u16 off, u8 v)
{
    __asm__ volatile("pushw %%es\n\tmovw %0, %%es\n\tmovb %2, %%es:(%%bx)\n\tpopw %%es"
                     : : "r"(seg), "b"(off), "q"(v) : "memory");
}

static u8 sabi_hdr[9];          /* what follows the signature */
static u16 sabi_port, sabi_seg, sabi_off;

static int sabi_find(void)
{
    u32 a = find(0xF0000, 0x100000, "SwSmi@", 6, 1);
    u16 i;
    if (!a || !phys_read(a, buf, 16))
        return 0;
    for (i = 0; i < 9; i++)
        sabi_hdr[i] = buf[6 + i];
    sabi_port = rd16(sabi_hdr);
    sabi_off = rd16(sabi_hdr + 5);
    sabi_seg = rd16(sabi_hdr + 7);
    return 1;
}

/* one call; in: 11 bytes or 0. Returns the completion byte, the answer in out[11]. */
static u8 sabi_call(u16 cmd, const u8 *in, u8 *out)
{
    u16 i;
    u8 done;
    outb(sabi_port, sabi_hdr[3]);                       /* open the data area */
    pokeb(sabi_seg, sabi_off + 0, (u8)SABI_MAIN);
    pokeb(sabi_seg, sabi_off + 1, (u8)(SABI_MAIN >> 8));
    pokeb(sabi_seg, sabi_off + 2, (u8)cmd);
    pokeb(sabi_seg, sabi_off + 3, (u8)(cmd >> 8));
    pokeb(sabi_seg, sabi_off + 4, 0);
    if (in)
        for (i = 0; i < 11; i++)
            pokeb(sabi_seg, sabi_off + 5 + i, in[i]);
    outb(sabi_port, sabi_hdr[2]);                       /* the call */
    outb(sabi_port, sabi_hdr[4]);                       /* close it again */
    done = peekb(sabi_seg, sabi_off + 4);
    for (i = 0; i < 11; i++)
        out[i] = peekb(sabi_seg, sabi_off + 5 + i);
    return done;
}

static void sabi_show(u16 cmd, const char *what, const u8 *in)
{
    u8 out[11], done;
    u16 i;
    str("  "); hex(cmd, 2); ch(' '); str(what); str(": ");
    flush_line();
    if (report >= 0)
        dos_commit(report);             /* on the disk before the BIOS is called */
    done = sabi_call(cmd, in, out);
    if (done != SABI_DONE) { str("not done ("); hex(done, 2); str(") "); }
    else if (out[0] == 0xFF) str("not known ");
    else str("ok ");
    for (i = 0; i < 11; i++) { ch(' '); hex(out[i], 2); }
    nl();
}

static int sabi_open(void)
{
    if (!sabi_find()) {
        str("  no \"SwSmi@\" signature: not this kind of Samsung BIOS\r\n");
        return 0;
    }
    str("  port "); hex(sabi_port, 4); str(", call "); hex(sabi_hdr[2], 2);
    str(", open "); hex(sabi_hdr[3], 2); str(", close "); hex(sabi_hdr[4], 2);
    str(", data area "); hex(sabi_seg, 4); ch(':'); hex(sabi_off, 4); nl();
    return 1;
}

static void sabi_gets(void)
{
    str("\r\n[Samsung BIOS calls]\r\n");
    if (!sabi_open())
        return;
    sabi_show(0x10, "brightness (0-8)", 0);
    sabi_show(0x12, "wireless button", 0);
    sabi_show(0x2D, "backlight on", 0);
    sabi_show(0x31, "performance level", 0);
    sabi_show(0x65, "battery life extender", 0);
    sabi_show(0x67, "USB charge", 0);
    sabi_show(0x69, "wireless status", 0);
}


static void sabi_bright(u8 level)
{
    u8 in[11];
    u16 i;
    str("\r\n[Samsung BIOS call: set brightness "); dec(level); str("]\r\n");
    if (!sabi_open())
        return;
    for (i = 0; i < 11; i++)
        in[i] = 0;
    in[0] = level;
    sabi_show(0x10, "brightness before", 0);
    backlight();
    str("\r\n");
    sabi_show(0x11, "set brightness", in);
    sabi_show(0x10, "brightness after", 0);
    backlight();
}

/* ------------------------------------------------------------ EC */

#define EC_DATA     0x62
#define EC_CMD      0x66

static int ec_wait(u8 mask, u8 want)
{
    u32 i;
    for (i = 0; i < 300000ul; i++)
        if ((inb(EC_CMD) & mask) == want)
            return 1;
    return 0;
}

static int ec_read(u8 addr, u8 *v)
{
    if (inb(EC_CMD) & 1)
        (void)inb(EC_DATA);             /* stale byte */
    if (!ec_wait(2, 0))
        return 0;
    outb(EC_CMD, 0x80);
    if (!ec_wait(2, 0))
        return 0;
    outb(EC_DATA, addr);
    if (!ec_wait(1, 1))
        return 0;
    *v = inb(EC_DATA);
    return 1;
}

static void ec_dump(int allowed)
{
    static u8 v[256];
    u16 i;
    u8 st = inb(EC_CMD);
    str("\r\n[Embedded controller]\r\n");
    if (!allowed) { str("  not read: /N\r\n"); return; }
    if (!ec_there) { str("  not read: the DSDT declares none\r\n"); return; }
    str("  status (port 66h) "); hex(st, 2); nl();
    if (st == 0xFF) { str("  not read: nothing answers on port 66h\r\n"); return; }
    for (i = 0; i < 256; i++)
        if (!ec_read((u8)i, &v[i])) {
            str("  it stopped answering at byte "); hex(i, 2); nl();
            break;
        }
    hex_block(v, i, 0);
}

/* ------------------------------------------------------------ keys */

/* INT 9: note the byte the keyboard controller holds, then let the BIOS have it */
extern u8 kb_buf[256];
extern volatile u16 kb_head;
extern u16 kb_old[2];
void kb_isr(void);
__asm__(".code16\n"
        ".globl _kb_isr\n"
        "_kb_isr:\n"
        "\tpushw %ax\n"
        "\tpushw %bx\n"
        "\tpushw %ds\n"
        "\tpushw %cs\n"
        "\tpopw %ds\n"
        "\tinb $0x60, %al\n"
        "\tmovw _kb_head, %bx\n"
        "\tmovb %al, _kb_buf(%bx)\n"
        "\tincb %bl\n"
        "\tmovw %bx, _kb_head\n"
        "\tpopw %ds\n"
        "\tpopw %bx\n"
        "\tpopw %ax\n"
        "\tljmpw *%cs:_kb_old\n"
        ".code16gcc\n");
u8 kb_buf[256];
volatile u16 kb_head;
u16 kb_old[2];

static void keys(void)
{
    u16 tail = 0, seg, n = 0;
    int e0 = 0;
    str("\r\n[Keys] every byte the keyboard sends. Press each Fn combination once, slowly;\r\n"
        "       Esc ends.\r\n");
    kb_old[0] = (u16)(u32)dos_getvect(9, &seg);
    kb_old[1] = seg;
    dos_setvect(9, our_seg(), (void *)kb_isr);
    for (;;) {
        u8 c;
        if (tail == (kb_head & 0xFF)) {
            __asm__ volatile("hlt");
            continue;
        }
        c = kb_buf[tail];
        tail = (tail + 1) & 0xFF;
        if (c == 0xE0 || c == 0xE1) {
            e0 = c;
            continue;
        }
        str("  "); dec(++n); str(": ");
        if (e0) { hex((u32)e0, 2); ch(' '); }
        hex(c & 0x7F, 2); str(c & 0x80 ? " up" : " down"); nl();
        if (report >= 0)
            dos_commit(report);
        if (!e0 && c == 0x81)           /* Esc released */
            break;
        e0 = 0;
    }
    dos_setvect(9, kb_old[1], (void *)(u32)kb_old[0]);
    while (1) {                         /* what the BIOS queued meanwhile */
        u16 ax, zf;
        __asm__ volatile("int $0x16\n\tsetz %%cl" : "=a"(ax), "=c"(zf) : "a"(0x0100), "c"(0) : "cc");
        if (zf & 1)
            break;
        __asm__ volatile("int $0x16" : "=a"(ax) : "a"(0) : "cc");
    }
}

/* ------------------------------------------------------------ main */

void dos_main(void)
{
    const u8 *volatile psp = (const u8 *)0x80;
    const u8 *cmd = psp;                /* the command tail in our PSP */
    int only_keys = 0, no_ec = 0, gets = 0, bright = -1, i;
    for (i = 1; i + 1 <= cmd[0]; i++)
        if (cmd[i] == '/') {
            u8 c = cmd[i + 1] & 0xDF;
            only_keys |= c == 'K';
            no_ec |= c == 'N';
            gets |= c == 'S';
            if (c == 'B') {
                int j = i + 2;
                while (j <= cmd[0] && cmd[j] == ' ')
                    j++;
                if (j <= cmd[0] && cmd[j] >= '0' && cmd[j] <= '8')
                    bright = cmd[j] - '0';
                else {
                    str("LAPDOS /B n: n is the brightness, 0 to 8\r\n");
                    return;
                }
            }
        }
    if (gets || bright >= 0) {
        report = dos_create(gets ? "LAPSABI.TXT" : "LAPBRI.TXT");
        str("LAPDOS - Samsung's BIOS calls\r\n");
        if (gets)
            sabi_gets();
        if (bright >= 0)
            sabi_bright((u8)bright);
        str("\r\nEnd of report.\r\n");
        if (report >= 0)
            dos_close(report);
        return;
    }
    report = dos_create(only_keys ? "LAPKEYS.TXT" : "LAPDOS.TXT");
    str("LAPDOS - what a laptop's machine file is worked out from (DOS)\r\n");
    if (report < 0)
        str("The report file could not be made here: on the screen only.\r\n");
    if (!only_keys) {
        smbios();
        acpi();
        pci_dump(0, 0, "host bridge");
        pci_dump(2, 0, "graphics");
        pci_dump(0x1F, 0, "LPC bridge");
        backlight();
        sabi();
        ec_dump(!no_ec);
        if (report >= 0)
            dos_commit(report);
    }
    keys();
    str("\r\nEnd of report.\r\n");
    if (report >= 0)
        dos_close(report);
}
