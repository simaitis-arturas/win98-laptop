/*
 * lapprobe.c - LAPPROBE.EXE: reads what a machine file for a new laptop is
 * worked out from, and writes it next to itself:
 *
 *   PROBEn.TXT     the report (n counts up: run it on mains and on battery)
 *   <table>.BIN    the BIOS's ACPI tables (DSDT.BIN is the one that names
 *                  the embedded controller's bytes; iasl -d reads it)
 *
 * In the report: the model (SMBIOS), the ACPI tables, PCI configuration of
 * the host bridge, the graphics chip and the LPC bridge, the graphics
 * chip's backlight registers, the embedded controller's 256 bytes, and
 * Samsung's BIOS call signature if the BIOS has one. Then a window stays
 * open: every key pressed in it is logged with its scan code, and so is
 * every embedded controller event and every byte of its memory that
 * changes - press each Fn key, pull the mains plug, close the window.
 *
 * It reads only (W98PROBE.VXD). The embedded controller is asked only when
 * the DSDT declares one (PNP0C09) and port 66h answers.
 *
 * ANSI Win32, no C runtime: runs on Windows 98.
 */
#include <windows.h>
#include "w98probe_api.h"

typedef unsigned char u8;
typedef unsigned long u32;

static HANDLE vxd = INVALID_HANDLE_VALUE, out = INVALID_HANDLE_VALUE;
static char dir[MAX_PATH];          /* our folder, with the last backslash */
static W98PROBE_REQ req;
static int ec_there;
static u8 ec_now[256], ec_ok[256];
static DWORD t0;

static void say(const char *fmt, ...)
{
    char b[1024];
    DWORD n;
    va_list a;
    va_start(a, fmt);
    n = (DWORD)wvsprintfA(b, fmt, a);
    va_end(a);
    WriteFile(out, b, n, &n, 0);
}

static int ask(u32 op, u32 addr, u32 value)
{
    DWORD n = 0;
    req.op = op;
    req.addr = addr;
    req.value = value;
    req.status = W98PROBE_REFUSED;
    if (!DeviceIoControl(vxd, W98PROBE_IOCTL, &req, sizeof(req), &req, sizeof(req), &n, 0))
        return 0;
    return req.status == W98PROBE_OK;
}

static int phys_read(u32 addr, void *buf, u32 len)
{
    u8 *p = buf;
    while (len) {
        u32 n = len > W98PROBE_DATA ? W98PROBE_DATA : len;
        if (!ask(W98PROBE_OP_PHYS_READ, addr, n))
            return 0;
        memcpy(p, req.data, n);
        p += n;
        addr += n;
        len -= n;
    }
    return 1;
}

static u32 rd32(const u8 *p) { return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }
static u32 rd16(const u8 *p) { return p[0] | (u32)p[1] << 8; }

static void hex_block(const u8 *p, u32 len, u32 base)
{
    u32 i, j;
    char line[80];
    for (i = 0; i < len; i += 16) {
        char *q = line + wsprintfA(line, "  %04lX:", base + i);
        for (j = 0; j < 16 && i + j < len; j++)
            q += wsprintfA(q, " %02X", p[i + j]);
        say("%s\r\n", line);
    }
}

static void save(const char *name, const void *p, u32 len)
{
    char path[MAX_PATH + 16];
    HANDLE f;
    DWORD n;
    wsprintfA(path, "%s%s", dir, name);
    f = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f == INVALID_HANDLE_VALUE)
        return;
    WriteFile(f, p, len, &n, 0);
    CloseHandle(f);
}

/* ---------------------------------------------------------------- SMBIOS */

static u8 bios[0x20000];            /* E0000h - FFFFFh */

static void smbios(void)
{
    static u8 t[8192];
    u32 i, len, addr, at = 0;
    say("\r\n[SMBIOS]\r\n");
    for (i = 0x10000; i < 0x20000; i += 16)
        if (!memcmp(bios + i, "_SM_", 4))
            break;
    if (i >= 0x20000) {
        say("  no _SM_ entry point\r\n");
        return;
    }
    len = rd16(bios + i + 0x16);
    addr = rd32(bios + i + 0x18);
    say("  entry at F%04lX, table at %08lX, %lu bytes, %lu structures\r\n", i - 0x10000, addr, len,
        rd16(bios + i + 0x1C));
    if (len > sizeof(t) - 2)
        len = sizeof(t) - 2;
    memset(t, 0, sizeof(t));
    if (!phys_read(addr, t, len)) {
        say("  the table could not be read\r\n");
        return;
    }
    while (at + 4 <= len) {
        u32 type = t[at], flen = t[at + 1], s = at + flen, n = 1;
        if (flen < 4 || s + 2 > len || type == 127)
            break;
        if (!t[s] && !t[s + 1])                 /* no strings: just the 00 00 */
            at = s + 2;
        else {                                  /* strings, each ending in 0, then one more 0 */
            while (s < len && t[s]) {
                if (type <= 3)                  /* BIOS, system, board, chassis */
                    say("  type %lu string %lu: %s\r\n", type, n, (char *)t + s);
                s += (u32)lstrlenA((char *)t + s) + 1;
                n++;
            }
            at = s + 1;
        }
    }
}

/* ------------------------------------------------------------------ ACPI */

static u8 *dsdt;
static u32 dsdt_len;

static u8 *table_read(u32 addr, u32 *len)
{
    u8 h[36], *p;
    if (!phys_read(addr, h, sizeof(h)))
        return 0;
    *len = rd32(h + 4);
    if (*len < 36 || *len > 0x100000)
        return 0;
    p = VirtualAlloc(0, *len, MEM_COMMIT, PAGE_READWRITE);
    if (p && !phys_read(addr, p, *len)) {
        VirtualFree(p, 0, MEM_RELEASE);
        p = 0;
    }
    return p;
}

static u8 *table_note(u32 addr, u32 *len, int *nth)
{
    char sig[5], oem[7], tid[9], name[16];
    u8 *p = table_read(addr, len);
    if (!p) {
        say("  %08lX: could not be read\r\n", addr);
        return 0;
    }
    memcpy(sig, p, 4); sig[4] = 0;
    memcpy(oem, p + 10, 6); oem[6] = 0;
    memcpy(tid, p + 16, 8); tid[8] = 0;
    if (*nth)
        wsprintfA(name, "%s%d.BIN", sig, *nth + 1);
    else
        wsprintfA(name, "%s.BIN", sig);
    (*nth)++;
    say("  %s at %08lX, %lu bytes, rev %u, OEM \"%s\" \"%s\" -> %s\r\n", sig, addr, *len, p[8], oem, tid, name);
    save(name, p, *len);
    return p;
}

static void acpi(void)
{
    static u8 ebda[1024];
    u8 w[2], *rsdp = 0, *rsdt, *t;
    u32 i, n, len, tl, rsdt_addr;
    int ssdt = 0, other = 0, one;
    say("\r\n[ACPI]\r\n");
    if (phys_read(0x40E, w, 2) && rd16(w) && phys_read(rd16(w) << 4, ebda, sizeof(ebda)))
        for (i = 0; i + 20 <= sizeof(ebda) && !rsdp; i += 16)
            if (!memcmp(ebda + i, "RSD PTR ", 8))
                rsdp = ebda + i;
    for (i = 0; i < sizeof(bios) && !rsdp; i += 16)
        if (!memcmp(bios + i, "RSD PTR ", 8))
            rsdp = bios + i;
    if (!rsdp) {
        say("  no RSD PTR: this BIOS has no ACPI tables\r\n");
        return;
    }
    rsdt_addr = rd32(rsdp + 16);
    say("  RSDP revision %u, RSDT at %08lX\r\n", rsdp[15], rsdt_addr);
    one = 0;
    rsdt = table_note(rsdt_addr, &len, &one);
    if (!rsdt)
        return;
    n = (len - 36) / 4;
    for (i = 0; i < n; i++) {
        u32 a = rd32(rsdt + 36 + 4 * i);
        u8 h[4];
        if (!phys_read(a, h, 4))
            continue;
        one = 0;
        t = table_note(a, &tl, !memcmp(h, "SSDT", 4) ? &ssdt : (other = 0, &other));
        if (t && !memcmp(t, "FACP", 4) && tl >= 116) {
            say("    SMI_CMD port %04lX, ACPI_ENABLE %02X, ACPI_DISABLE %02X, PM1a_EVT %04lX, PM1a_CNT %04lX, "
                "PM_TMR %04lX, GPE0 %04lX\r\n", rd32(t + 48), t[52], t[53], rd32(t + 56), rd32(t + 64),
                rd32(t + 76), rd32(t + 80));
            say("    FACS at %08lX, DSDT at %08lX\r\n", rd32(t + 36), rd32(t + 40));
            dsdt = table_note(rd32(t + 40), &dsdt_len, &one);
        }
    }
    if (dsdt) {         /* an embedded controller is a device with the id PNP0C09 (EISAID bytes 41 D0 0C 09) */
        static const u8 ec_id[4] = { 0x41, 0xD0, 0x0C, 0x09 };
        for (i = 0; i + 4 <= dsdt_len && !ec_there; i++)
            if (!memcmp(dsdt + i, ec_id, 4))
                ec_there = 1;
        say("  DSDT declares an embedded controller (PNP0C09): %s\r\n", ec_there ? "yes" : "no");
    }
}

/* ------------------------------------------------------------------- PCI */

static u32 pci_rd(u32 dev, u32 fn, u32 off)
{
    return ask(W98PROBE_OP_PCI_READ, dev << 11 | fn << 8 | off, 0) ? req.value : 0xFFFFFFFFul;
}

static void pci_dump(u32 dev, u32 fn, const char *what)
{
    u8 c[256];
    u32 i, v;
    v = pci_rd(dev, fn, 0);
    say("\r\n[PCI 00:%02lX.%lu %s] id %04lX:%04lX\r\n", dev, fn, what, v & 0xFFFF, v >> 16);
    if ((v & 0xFFFF) == 0xFFFF)
        return;
    for (i = 0; i < 256; i += 4) {
        v = pci_rd(dev, fn, i);
        c[i] = (u8)v; c[i + 1] = (u8)(v >> 8); c[i + 2] = (u8)(v >> 16); c[i + 3] = (u8)(v >> 24);
    }
    hex_block(c, 256, 0);
}

/* the graphics chip's backlight and panel power registers (Intel, MMIO in BAR0) */
static void backlight(void)
{
    u8 r[0x70];
    u32 id = pci_rd(2, 0, 0), bar = pci_rd(2, 0, 0x10) & 0xFFFFFFF0ul;
    say("\r\n[Backlight]\r\n");
    if ((id & 0xFFFF) != 0x8086 || !bar || bar == 0xFFFFFFF0ul) {
        say("  no Intel graphics chip at 00:02.0\r\n");
        return;
    }
    say("  graphics %04lX:%04lX, registers at %08lX, LBB (config F4h) %02lX\r\n", id & 0xFFFF, id >> 16, bar,
        pci_rd(2, 0, 0xF4) & 0xFF);
    if (!phys_read(bar + 0x61200, r, sizeof(r))) {
        say("  the registers could not be read\r\n");
        return;
    }
    say("  PP_STATUS %08lX  PP_CONTROL %08lX\r\n", rd32(r + 0x00), rd32(r + 0x04));
    say("  BLC_PWM_CTL2 %08lX  BLC_PWM_CTL %08lX  BLC_HIST_CTL %08lX\r\n", rd32(r + 0x50), rd32(r + 0x54),
        rd32(r + 0x60));
}

/* Samsung's BIOS interface (SABI), as Linux's samsung-laptop driver finds
 * it: a signature in the BIOS segment, then a header with the SMI port */
static void sabi(void)
{
    static const char *const sig[] = { "SECLINUX", "SwSmi@", "SMI@", "SECWIN", 0 };
    u32 i;
    int k, found = 0;
    say("\r\n[Samsung BIOS interface]\r\n");
    for (k = 0; sig[k]; k++) {
        u32 n = (u32)lstrlenA(sig[k]);
        for (i = 0x10000; i + n + 32 <= 0x20000; i++)
            if (!memcmp(bios + i, sig[k], n)) {
                say("  \"%s\" at F%04lX:\r\n", sig[k], i - 0x10000);
                hex_block(bios + i, 48, 0xF0000 + i - 0x10000);
                found = 1;
                break;
            }
    }
    if (!found)
        say("  no signature in F0000h-FFFFFh\r\n");
}

/* -------------------------------------------------------------------- EC */

static int ec_read_all(u8 *v, u8 *ok)
{
    u32 i;
    int any = 0;
    for (i = 0; i < 256; i++) {
        ok[i] = (u8)ask(W98PROBE_OP_EC_READ, i, 0);
        v[i] = ok[i] ? (u8)req.value : 0;
        any |= ok[i];
        if (i == 7 && !any)         /* it does not answer: do not wait 256 timeouts */
            return 0;
    }
    return any;
}

static void ec_dump(void)
{
    u32 st = 0xFF;
    say("\r\n[Embedded controller]\r\n");
    if (!ec_there) {
        say("  not read: the DSDT declares none\r\n");
        return;
    }
    if (ask(W98PROBE_OP_EC_STATUS, 0, 0))
        st = req.value;
    say("  status (port 66h) %02lX\r\n", st);
    if (st == 0xFF) {
        say("  not read: nothing answers on port 66h\r\n");
        ec_there = 0;
        return;
    }
    if (!ec_read_all(ec_now, ec_ok)) {
        say("  it did not answer the read command\r\n");
        ec_there = 0;
        return;
    }
    hex_block(ec_now, 256, 0);
}

/* ------------------------------------------------------- the key window */

#define IDT_POLL    1
#define IDT_EC      2

static void stamp(char *b)
{
    DWORD t = GetTickCount() - t0;
    wsprintfA(b, "%4lu.%lu", t / 1000, t % 1000 / 100);
}

static LRESULT CALLBACK wnd_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    char ts[16];
    switch (m) {
    case WM_KEYDOWN: case WM_KEYUP: case WM_SYSKEYDOWN: case WM_SYSKEYUP:
        if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN)
            if (lp & 0x40000000)        /* a repeat */
                return 0;
        stamp(ts);
        say("  %s  key %s  scan %s%02lX  vk %02lX\r\n", ts, m == WM_KEYUP || m == WM_SYSKEYUP ? "up  " : "down",
            lp & 0x01000000 ? "E0 " : "", ((u32)lp >> 16) & 0xFF, (u32)wp & 0xFF);
        return 0;
    case WM_SYSCHAR:
        return 0;
    case WM_TIMER:
        if (!ec_there)
            return 0;
        if (wp == IDT_POLL) {           /* an event waiting (SCI_EVT, bit 5)? take its number */
            if (ask(W98PROBE_OP_EC_STATUS, 0, 0) && req.value != 0xFF && (req.value & 0x20) &&
                ask(W98PROBE_OP_EC_QUERY, 0, 0)) {
                stamp(ts);
                say("  %s  EC event %02lX\r\n", ts, req.value);
            }
        } else {
            static u8 v[256], ok[256];
            u32 i;
            if (!ec_read_all(v, ok))
                return 0;
            stamp(ts);
            for (i = 0; i < 256; i++)
                if (ok[i] && ec_ok[i] && v[i] != ec_now[i]) {
                    say("  %s  EC[%02lX] %02X -> %02X\r\n", ts, i, ec_now[i], v[i]);
                    ec_now[i] = v[i];
                }
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT r;
        HDC dc = BeginPaint(w, &ps);
        static const char text[] =
            "The hardware report is written.\n\n"
            "Now, with this window in front:\n"
            "  1. Press every Fn key combination once (Fn+F1 ... Fn+F12, Fn+arrows),\n"
            "      slowly, and note the order.\n"
            "  2. Pull the mains plug, wait ten seconds, put it back.\n"
            "  3. Close this window.\n\n"
            "Everything is logged to the PROBE file next to this program.";
        GetClientRect(w, &r);
        r.left += 12; r.top += 12;
        SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        DrawTextA(dc, text, -1, &r, DT_LEFT | DT_WORDBREAK);
        EndPaint(w, &ps);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    char path[MAX_PATH + 32], dev[MAX_PATH + 40];
    WNDCLASSA wc;
    HWND w;
    MSG msg;
    SYSTEMTIME now;
    int i;

    GetModuleFileNameA(0, dir, MAX_PATH);
    for (i = lstrlenA(dir); i > 0 && dir[i - 1] != '\\'; i--)
        ;
    dir[i] = 0;
    wsprintfA(dev, "\\\\.\\%sW98PROBE.VXD", dir);
    vxd = CreateFileA(dev, 0, 0, 0, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, 0);
    if (vxd == INVALID_HANDLE_VALUE || !ask(W98PROBE_OP_VERSION, 0, 0)) {
        MessageBoxA(0, "W98PROBE.VXD could not be loaded. It has to be in the same folder as LAPPROBE.EXE, "
                    "on a disk that can be written to, under Windows 98.", "Laptop probe", MB_ICONSTOP);
        return 1;
    }
    for (i = 1; i < 100; i++) {
        wsprintfA(path, "%sPROBE%d.TXT", dir, i);
        if (GetFileAttributesA(path) == 0xFFFFFFFF)
            break;
    }
    out = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (out == INVALID_HANDLE_VALUE) {
        MessageBoxA(0, "The report could not be written next to LAPPROBE.EXE. Copy the folder to the hard "
                    "disk and run it there.", "Laptop probe", MB_ICONSTOP);
        return 1;
    }
    t0 = GetTickCount();
    GetLocalTime(&now);
    say("LAPPROBE - what a laptop's machine file is worked out from\r\n%04u-%02u-%02u %02u:%02u\r\n",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute);
    {
        SYSTEM_POWER_STATUS ps;
        if (GetSystemPowerStatus(&ps))
            say("Windows' power status: ACLine %u, BatteryFlag %02X, BatteryLifePercent %u\r\n", ps.ACLineStatus,
                ps.BatteryFlag, ps.BatteryLifePercent);
    }
    if (!phys_read(0xE0000, bios, sizeof(bios)))
        say("the BIOS area E0000h-FFFFFh could not be read\r\n");
    smbios();
    acpi();
    pci_dump(0, 0, "host bridge");
    pci_dump(2, 0, "graphics");
    pci_dump(0x1F, 0, "LPC bridge");
    backlight();
    sabi();
    ec_dump();
    say("\r\n[Keys and events] seconds since the start; press each Fn key, pull the mains plug\r\n");
    FlushFileBuffers(out);

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorA(0, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "LapProbe";
    RegisterClassA(&wc);
    w = CreateWindowExA(0, "LapProbe", "Laptop probe - press the Fn keys, then close", WS_OVERLAPPED | WS_CAPTION |
                        WS_SYSMENU | WS_VISIBLE, 60, 60, 460, 240, 0, 0, inst, 0);
    SetTimer(w, IDT_POLL, 100, 0);
    SetTimer(w, IDT_EC, 2000, 0);
    SetForegroundWindow(w);
    while (GetMessageA(&msg, 0, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    say("\r\nEnd of report.\r\n");
    CloseHandle(out);
    CloseHandle(vxd);
    return 0;
}
