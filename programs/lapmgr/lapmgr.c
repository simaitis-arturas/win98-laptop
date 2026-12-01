/* lapmgr.c - LAPMGR.EXE, "Laptop Manager": processor speed and temperature
 * in the tray, and the laptop's settings in its menu (Windows 98, ANSI
 * Win32, no C runtime).
 *
 * W98CPU.VXD does the ring-0 work. Every second Laptop Manager reads the
 * processor through it, decides the speed (Auto: full speed while busy, the low speed
 * once mostly idle for a few seconds; or Eco / Performance fixed) and shows the
 * speed, load and temperature in the icon's tooltip. The fan itself belongs
 * to the laptop's embedded controller: a cooler processor is what slows it.
 *
 * It also hides the card readers' drive letters in My Computer while their
 * slots are empty (see "the card drives" below).
 *
 * lapmgr.log (next to the exe): what the processor reported at start, then
 * one line a minute. */
#include <windows.h>
#include <shlobj.h>
#include <stdarg.h>
#include "w98cpu_api.h"
#include "cpulogic.h"
#include "battery.h"
#include "w98keys_api.h"
#include "machine.h"

#define APP_NAME        "Laptop Manager"
#define CPU_BUILD       "10"
#define WM_TRAY         (WM_APP + 10)
#define TRAY_ID         1
#define BAT_TRAY_ID     2       /* the battery's own icon */
#define BAT_EVERY        10      /* seconds between two looks at the battery */
#define TICK_TIMER      1

#define IDM_MODE        200     /* + MODE_* */
#define IDM_DETAILS     230
#define IDM_EXIT        231
#define IDM_NEEDFN      232
#define IDM_HIDECARDS   233
#define IDM_SHOWBAT     234
#define IDM_LETTER      300     /* + card * 32 + (letter - 'A') */

#define MODE_AUTO       0
#define MODE_ECO      1
#define MODE_PERF       2
#define MODE_LAST       MODE_PERF
/* build 2 also offered "Silent" (clock modulation, modes 3-5). On the VAIO it
 * made no difference: Silent 12.5 % felt the same as Eco (then "Quiet") and ran as warm, so
 * it is gone and a saved Silent setting becomes Auto. The VxD keeps the call;
 * Laptop Manager only uses it to switch modulation off. */

#define REG_APP "Software\\LaptopManager"

/* Win95/98 NOTIFYICONDATA (version 1) */
typedef struct {
    DWORD cbSize;
    HWND hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    HICON hIcon;
    CHAR szTip[64];
} NID98;

static HINSTANCE hinst;
static HWND main_wnd;
static UINT taskbar_created_msg;
static HANDLE vxd = INVALID_HANDLE_VALUE;
static W98CPU_INFO cur, prev;
static int have_prev;
static struct speeds spd;
static unsigned long tsc_khz;           /* measured at the start, with plain HLT idle */
static DWORD prev_ms;
static struct autostate autos = { 1, 0 };
static int mode = MODE_AUTO;
static unsigned busy_pm;
static int temp_c = -1;
static unsigned long start_tsc_kc;
static DWORD start_ms;
static char status_text[64];

/* ------------------------------------------------------------- log */

static char log_path[MAX_PATH];

static void cpu_log(const char *fmt, ...)
{
    char line[400];
    SYSTEMTIME t;
    va_list ap;
    int n;
    HANDLE f;
    DWORD w;
    if (!log_path[0])
        return;
    GetLocalTime(&t);
    n = wsprintfA(line, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_start(ap, fmt);
    n += wvsprintfA(line + n, fmt, ap);
    va_end(ap);
    line[n++] = '\r';
    line[n++] = '\n';
    f = CreateFileA(log_path, GENERIC_WRITE, FILE_SHARE_READ, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (f != INVALID_HANDLE_VALUE) {
        SetFilePointer(f, 0, 0, FILE_END);
        WriteFile(f, line, (DWORD)n, &w, 0);
        CloseHandle(f);
    }
}

/* a log is only kept when the program is started with /log (troubleshooting) */
static int log_wanted(void)
{
    const char *c = GetCommandLineA();
    for (; *c; c++)
        if (c[0] == '/' && (c[1] | 32) == 'l' && (c[2] | 32) == 'o' && (c[3] | 32) == 'g')
            return 1;
    return 0;
}

static void log_init(void)
{
    HANDLE f;
    int i;
    if (!log_wanted())
        return;                     /* log_path stays empty: nothing is written */
    GetModuleFileNameA(0, log_path, MAX_PATH);
    for (i = lstrlenA(log_path); i > 0 && log_path[i - 1] != '\\'; i--)
        ;
    lstrcpyA(log_path + i, "lapmgr.log");
    f = CreateFileA(log_path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD sz = GetFileSize(f, 0);
        CloseHandle(f);
        if (sz != 0xFFFFFFFF && sz > 64 * 1024)
            DeleteFileA(log_path);
    }
}

/* ------------------------------------------------------------- settings */

static DWORD reg_dword(const char *name, DWORD def)
{
    HKEY k;
    DWORD v = def, t, sz = sizeof(v);
    int ok;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_APP, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return def;
    ok = RegQueryValueExA(k, name, 0, &t, (BYTE *)&v, &sz) == ERROR_SUCCESS && t == REG_DWORD;
    RegCloseKey(k);
    return ok ? v : def;
}

static void reg_set_dword(const char *name, DWORD v)
{
    HKEY k;
    if (RegCreateKeyA(HKEY_CURRENT_USER, REG_APP, &k) == ERROR_SUCCESS) {
        RegSetValueExA(k, name, 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
        RegCloseKey(k);
    }
}

/* ------------------------------------------------------------- VxD */

static int vxd_info(W98CPU_INFO *inf)
{
    DWORD r = 0;
    ZeroMemory(inf, sizeof(*inf));
    /* a version 1 VxD (still loaded until the restart) returns less */
    return DeviceIoControl(vxd, W98CPU_IOCTL_INFO, 0, 0, inf, sizeof(*inf), &r, 0) && r >= W98CPU_INFO_V1_SIZE;
}

static int vxd_set(DWORD what, DWORD value)
{
    W98CPU_SET s;
    DWORD r = 0;
    s.what = what;
    s.value = value;
    return DeviceIoControl(vxd, W98CPU_IOCTL_SET, &s, sizeof(s), 0, 0, &r, 0) != 0;
}

static int vxd_load(void)
{
    char path[MAX_PATH + 8], dev[MAX_PATH + 16];
    int i = (int)GetSystemDirectoryA(path, MAX_PATH);
    /* installed in the Windows SYSTEM folder; otherwise next to the exe */
    if (i > 0 && i < MAX_PATH - 12) {
        lstrcpyA(path + i, path[i - 1] == '\\' ? "W98CPU.VXD" : "\\W98CPU.VXD");
        if (GetFileAttributesA(path) == 0xFFFFFFFF)
            i = 0;
    } else
        i = 0;
    if (!i) {
        GetModuleFileNameA(0, path, MAX_PATH);
        for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
            ;
        lstrcpyA(path + i, "W98CPU.VXD");
    }
    wsprintfA(dev, "\\\\.\\%s", path);
    vxd = CreateFileA(dev, 0, 0, 0, OPEN_EXISTING, 0, 0);
    if (vxd == INVALID_HANDLE_VALUE) {
        cpu_log("CreateFile(%s) failed, error %lu", dev, GetLastError());
        return 0;
    }
    if (!vxd_info(&cur)) {
        cpu_log("W98CPU.VXD: INFO failed");
        return 0;
    }
    if (cur.version < W98CPU_VERSION)
        cpu_log("W98CPU.VXD version %lu is loaded, this Laptop Manager wants %u: the deeper pause "
                "comes after Windows restarts", cur.version, W98CPU_VERSION);
    return 1;
}

static unsigned long kc(unsigned long lo, unsigned long hi)
{
    return (lo >> 10) | (hi << 22);
}

/* ------------------------------------------------------------- speed */

static int want_high(void)
{
    return mode == MODE_PERF || (mode == MODE_AUTO && autos.high);
}

static int v2(void)
{
    return cur.version >= 2;
}

static void apply_speed(void)
{
    unsigned want;
    if (!spd.ok)
        return;
    want = want_high() ? spd.hfm : spd.lfm;
    if ((cur.perf_ctl_lo & 0xFFFF) != want && !vxd_set(W98CPU_SET_PERF, want))
        cpu_log("speed %04X refused", want);
    if (v2() && cur.throttle && !vxd_set(W98CPU_SET_THROTTLE, 0))     /* left on by build 2 */
        cpu_log("throttle off refused");
}

/* the idle wait: always the deeper pause (C2), plain HLT where this VxD or
 * processor lacks it. Not a menu choice since build 5: on the VAIO it took
 * 99.9 % of idle waits with no side effects, so there is nothing to pick. */
static unsigned long idle_effective(void)
{
    return v2() && (cur.flags & W98CPU_F_C2) ? W98CPU_IDLE_C2 : W98CPU_IDLE_HLT;
}

static unsigned ghz100(unsigned ratio)     /* GHz x 100 */
{
    return (unsigned)((unsigned long)ratio * spd.bus_khz / 10000);
}

static unsigned eff_ghz100(void)
{
    return ghz100(cpu_cur_ratio(cur.perf_status_lo));
}

/* ------------------------------------------------------------- tray icon */

static HICON cur_icon;
static int icon_key = -1;

/* 16x16 chip: legs on all sides, the body coloured by temperature, filled
 * to the top at full speed and halfway at the low speed */
static HICON make_icon(COLORREF body, int full)
{
    HDC screen = GetDC(0), dc = CreateCompatibleDC(screen);
    HBITMAP color_bm = CreateCompatibleBitmap(screen, 16, 16);
    HBITMAP mask_bm = CreateBitmap(16, 16, 1, 1, 0);
    HBRUSH fill = CreateSolidBrush(body), dark = CreateSolidBrush(RGB(40, 40, 40)),
           leg = CreateSolidBrush(RGB(150, 150, 150));
    HGDIOBJ old_bm;
    ICONINFO ii;
    HICON icon;
    RECT r;
    int i;

    /* mask: white = transparent; the body and the legs are drawn */
    old_bm = SelectObject(dc, mask_bm);
    PatBlt(dc, 0, 0, 16, 16, WHITENESS);
    SetRect(&r, 3, 3, 13, 13);
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    for (i = 0; i < 3; i++) {
        SetRect(&r, 4 + i * 3, 0, 6 + i * 3, 3); FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        SetRect(&r, 4 + i * 3, 13, 6 + i * 3, 16); FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        SetRect(&r, 0, 4 + i * 3, 3, 6 + i * 3); FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        SetRect(&r, 13, 4 + i * 3, 16, 6 + i * 3); FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    }
    /* colour */
    SelectObject(dc, color_bm);
    PatBlt(dc, 0, 0, 16, 16, BLACKNESS);
    for (i = 0; i < 3; i++) {
        SetRect(&r, 4 + i * 3, 0, 6 + i * 3, 3); FillRect(dc, &r, leg);
        SetRect(&r, 4 + i * 3, 13, 6 + i * 3, 16); FillRect(dc, &r, leg);
        SetRect(&r, 0, 4 + i * 3, 3, 6 + i * 3); FillRect(dc, &r, leg);
        SetRect(&r, 13, 4 + i * 3, 16, 6 + i * 3); FillRect(dc, &r, leg);
    }
    SetRect(&r, 3, 3, 13, 13);
    FillRect(dc, &r, dark);
    SetRect(&r, 4, full ? 4 : 8, 12, 12);
    FillRect(dc, &r, fill);
    /* Windows 98 will not delete a bitmap that is still selected (GDI leak) */
    SelectObject(dc, old_bm);
    ii.fIcon = TRUE;
    ii.xHotspot = ii.yHotspot = 0;
    ii.hbmMask = mask_bm;
    ii.hbmColor = color_bm;
    icon = CreateIconIndirect(&ii);
    DeleteObject(fill);
    DeleteObject(dark);
    DeleteObject(leg);
    DeleteObject(color_bm);
    DeleteObject(mask_bm);
    DeleteDC(dc);
    ReleaseDC(0, screen);
    return icon;
}

static void tray_update(int add)
{
    static char shown_tip[64];
    NID98 nid;
    int bucket = temp_c < 0 ? 0 : temp_c < 60 ? 1 : temp_c < 75 ? 2 : 3;
    int full = spd.ok ? cpu_cur_ratio(cur.perf_status_lo) >= spd.hi_ratio : 1;
    int key = bucket * 2 + full;
    static const COLORREF colours[4] = { RGB(128, 128, 128), RGB(0, 170, 0), RGB(230, 180, 0), RGB(220, 0, 0) };
    char tip[64];

    if (spd.ok && cur.version)
        wsprintfA(tip, "CPU %u.%02u GHz, %u%% busy", eff_ghz100() / 100, eff_ghz100() % 100, (busy_pm + 5) / 10);
    else if (cur.version)
        wsprintfA(tip, "CPU %u%% busy", (busy_pm + 5) / 10);
    else
        lstrcpyA(tip, status_text[0] ? status_text : "CPU");
    if (temp_c >= 0)
        wsprintfA(tip + lstrlenA(tip), ", %d C", temp_c);
    if (cur.version) {
        static const char *const names[MODE_LAST + 1] = { " (Auto)", " (Eco)", " (Performance)" };
        lstrcatA(tip, names[mode]);
    }

    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_TIP;
    if (add || key != icon_key || !cur_icon) {
        HICON old = cur_icon;
        cur_icon = key != icon_key || !cur_icon ? make_icon(colours[bucket], full) : cur_icon;
        if (old && old != cur_icon)
            DestroyIcon(old);
        icon_key = key;
        nid.uFlags |= NIF_ICON | NIF_MESSAGE;
    } else if (!lstrcmpA(tip, shown_tip))
        return;                     /* nothing changed */
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = cur_icon;
    lstrcpynA(nid.szTip, tip, sizeof(nid.szTip));
    lstrcpyA(shown_tip, tip);
    Shell_NotifyIconA(add ? NIM_ADD : NIM_MODIFY, (NOTIFYICONDATAA *)&nid);
}

static void tray_remove(void)
{
    NID98 nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = TRAY_ID;
    Shell_NotifyIconA(NIM_DELETE, (NOTIFYICONDATAA *)&nid);
}

/* ------------------------------------------------------------- battery
 * A second icon next to the clock: how full the battery is, and whether the
 * computer runs on mains power. Windows 98 shows a battery only when it runs
 * on ACPI or APM, which this VAIO's Windows does not; the embedded
 * controller has the numbers all the same (battery.h), and FnKeys' helper
 * W98KEYS.VXD reads its memory. If Windows does know the battery, Windows
 * is asked and the controller is left alone: it then belongs to Windows'
 * ACPI driver, and two talking to it at once confuse it. */
static HANDLE keys_vxd = INVALID_HANDLE_VALUE;
static struct battery bat;
static HICON bat_icon;
static int bat_icon_key = -1, bat_shown, bat_warned;
static int show_battery = 1;        /* "Show battery" in the menu (ShowBattery) */

static int ec_byte(unsigned long addr, unsigned *v)
{
    W98KEYS_REQ r;
    DWORD got = 0;
    r.op = W98KEYS_OP_EC_READ;
    r.addr = addr;
    r.value = 0;
    r.status = W98KEYS_TIMEOUT;
    r.result = 0;
    if (!DeviceIoControl(keys_vxd, W98KEYS_IOCTL, &r, sizeof(r), &r, sizeof(r), &got, 0) || got < sizeof(r) ||
        r.status != W98KEYS_OK)
        return 0;
    *v = (unsigned)r.value & 0xFF;
    return 1;
}

/* W98KEYS.VXD, where FnKeys has it (Windows' SYSTEM folder, else next to us) */
static void keys_vxd_load(void)
{
    char path[MAX_PATH + 16], dev[MAX_PATH + 24];
    int i = (int)GetSystemDirectoryA(path, MAX_PATH);
    if (i > 0 && i < MAX_PATH - 12) {
        lstrcpyA(path + i, path[i - 1] == '\\' ? "W98KEYS.VXD" : "\\W98KEYS.VXD");
        if (GetFileAttributesA(path) == 0xFFFFFFFF)
            i = 0;
    } else
        i = 0;
    if (!i) {
        GetModuleFileNameA(0, path, MAX_PATH);
        for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
            ;
        lstrcpyA(path + i, "W98KEYS.VXD");
    }
    wsprintfA(dev, "\\\\.\\%s", path);
    keys_vxd = CreateFileA(dev, 0, 0, 0, OPEN_EXISTING, 0, 0);
    if (keys_vxd == INVALID_HANDLE_VALUE)
        cpu_log("battery: CreateFile(%s) failed, error %lu (FnKeys not installed?)", dev, GetLastError());
}

static void battery_read(void)
{
    static int logged = -1;
    SYSTEM_POWER_STATUS ps;
    unsigned lo = 0, hi = 0, abst = 0, rsoc = 0;
    int from = 0;

    bat.known = 0;
    if (GetSystemPowerStatus(&ps))
        battery_from_windows(ps.ACLineStatus, ps.BatteryFlag, ps.BatteryLifePercent, &bat);
    if (bat.known)
        from = 1;
    else {
        if (keys_vxd == INVALID_HANDLE_VALUE && logged < 0)
            keys_vxd_load();
        if (keys_vxd != INVALID_HANDLE_VALUE && ec_byte(MACHINE_EC_BATD_LO, &lo) && ec_byte(MACHINE_EC_BATD_HI, &hi) &&
            ec_byte(MACHINE_EC_ABST, &abst) && ec_byte(MACHINE_EC_RSOC, &rsoc)) {
            battery_from_ec(lo | hi << 8, abst, rsoc, &bat);
            from = 2;
        }
    }
    /* what was read, when it changes */
    {
        int key = bat.known ? from << 20 | bat.present << 18 | bat.ac << 17 | bat.charging << 16 | bat.percent : 0;
        if (key != logged) {
            if (from == 2)
                cpu_log("battery: EC BATD %02X%02Xh ABST %02Xh RSOC %u -> %s%s%s %d%%", hi, lo, abst, rsoc,
                        bat.present ? "battery" : "no battery", bat.ac ? ", mains" : "",
                        bat.charging ? ", charging" : "", bat.percent);
            else if (from == 1)
                cpu_log("battery: Windows says AC %u, flag %02Xh, %u%%", ps.ACLineStatus, ps.BatteryFlag,
                        ps.BatteryLifePercent);
            else
                cpu_log("battery: not known (Windows does not say, the EC was not read)");
            logged = key;
        }
    }
}

/* 16x16. On mains power a plug; on the battery, a battery lying on its side,
 * filled from the left as far as it is charged (red at 10 percent and less,
 * yellow at 25). How full the battery is on mains power is in the tooltip. */
static HICON make_battery_icon(const struct battery *b)
{
    HDC screen = GetDC(0), dc = CreateCompatibleDC(screen);
    HBITMAP color_bm = CreateCompatibleBitmap(screen, 16, 16);
    HBITMAP mask_bm = CreateBitmap(16, 16, 1, 1, 0);
    COLORREF level = b->percent <= 10 ? RGB(220, 0, 0) : b->percent <= 25 ? RGB(230, 180, 0) : RGB(0, 170, 0);
    HBRUSH fill = CreateSolidBrush(level), dark = CreateSolidBrush(RGB(40, 40, 40)),
           empty = CreateSolidBrush(RGB(255, 255, 255)), plug = CreateSolidBrush(RGB(0, 0, 160)),
           metal = CreateSolidBrush(RGB(150, 150, 150));
    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    HGDIOBJ old_bm;
    ICONINFO ii;
    HICON icon;
    RECT r;
    int w = (b->percent * 10 + 50) / 100;      /* of 10 pixels */

    /* mask: white = transparent */
    old_bm = SelectObject(dc, mask_bm);
    PatBlt(dc, 0, 0, 16, 16, WHITENESS);
    if (b->ac) {
        SetRect(&r, 5, 1, 7, 5); FillRect(dc, &r, black);       /* two prongs */
        SetRect(&r, 9, 1, 11, 5); FillRect(dc, &r, black);
        SetRect(&r, 3, 5, 13, 11); FillRect(dc, &r, black);     /* the body */
        SetRect(&r, 6, 11, 10, 13); FillRect(dc, &r, black);    /* its neck */
        SetRect(&r, 7, 13, 9, 16); FillRect(dc, &r, black);     /* the cable */
    } else {
        SetRect(&r, 1, 4, 14, 12); FillRect(dc, &r, black);     /* the body */
        SetRect(&r, 14, 6, 16, 10); FillRect(dc, &r, black);    /* its tip */
    }
    SelectObject(dc, color_bm);
    PatBlt(dc, 0, 0, 16, 16, BLACKNESS);
    if (b->ac) {
        SetRect(&r, 5, 1, 7, 5); FillRect(dc, &r, metal);
        SetRect(&r, 9, 1, 11, 5); FillRect(dc, &r, metal);
        SetRect(&r, 3, 5, 13, 11); FillRect(dc, &r, dark);
        SetRect(&r, 4, 6, 12, 10); FillRect(dc, &r, plug);
        SetRect(&r, 6, 11, 10, 13); FillRect(dc, &r, dark);
        SetRect(&r, 7, 13, 9, 16); FillRect(dc, &r, dark);
    } else {
        SetRect(&r, 1, 4, 14, 12); FillRect(dc, &r, dark);
        SetRect(&r, 14, 6, 16, 10); FillRect(dc, &r, dark);
        SetRect(&r, 2, 5, 13, 11); FillRect(dc, &r, empty);
        if (w > 0) {
            SetRect(&r, 2, 5, 2 + w + (w >= 10), 11); FillRect(dc, &r, fill);
        }
    }
    /* Windows 98 will not delete a bitmap that is still selected (GDI leak) */
    SelectObject(dc, old_bm);
    ii.fIcon = TRUE;
    ii.xHotspot = ii.yHotspot = 0;
    ii.hbmMask = mask_bm;
    ii.hbmColor = color_bm;
    icon = CreateIconIndirect(&ii);
    DeleteObject(fill);
    DeleteObject(dark);
    DeleteObject(empty);
    DeleteObject(plug);
    DeleteObject(metal);
    DeleteObject(color_bm);
    DeleteObject(mask_bm);
    DeleteDC(dc);
    ReleaseDC(0, screen);
    return icon;
}

static void battery_tray_remove(void)
{
    NID98 nid;
    if (!bat_shown)
        return;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = BAT_TRAY_ID;
    Shell_NotifyIconA(NIM_DELETE, (NOTIFYICONDATAA *)&nid);
    bat_shown = 0;
}

/* add: the icon has to be put there anew (Explorer restarted) */
static void battery_tray_update(int add)
{
    static char shown_tip[64];
    NID98 nid;
    char tip[64];
    int key;

    if (!bat.known || !show_battery) {      /* nothing to show, or not wanted: no icon */
        battery_tray_remove();
        return;
    }
    if (add)
        bat_shown = 0;
    battery_tip(&bat, tip);
    /* what the picture shows: the plug, or the battery's fill and colour */
    key = bat.ac ? 1 << 9 : (bat.percent * 10 + 50) / 100 << 2 | (bat.percent <= 10) << 1 | (bat.percent <= 25);
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = main_wnd;
    nid.uID = BAT_TRAY_ID;
    nid.uFlags = NIF_TIP;
    if (!bat_shown || key != bat_icon_key || !bat_icon) {
        if (key != bat_icon_key || !bat_icon) {
            HICON old = bat_icon;
            bat_icon = make_battery_icon(&bat);
            if (old)
                DestroyIcon(old);
            bat_icon_key = key;
        }
        nid.uFlags |= NIF_ICON | NIF_MESSAGE;
    } else if (!lstrcmpA(tip, shown_tip))
        return;                     /* nothing changed */
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = bat_icon;
    lstrcpynA(nid.szTip, tip, sizeof(nid.szTip));
    lstrcpyA(shown_tip, tip);
    Shell_NotifyIconA(bat_shown ? NIM_MODIFY : NIM_ADD, (NOTIFYICONDATAA *)&nid);
    bat_shown = 1;
}

/* With /log: the embedded controller's whole memory, once in full and then
 * every byte that has changed since the last look. Which bytes hold the
 * battery's state is known from the BIOS's ACPI code only; this shows what
 * the controller really keeps there, and what moves when the power adapter
 * is pulled or the battery drains. */
static void ec_log_memory(void)
{
    static unsigned char last[256];
    static int have;
    unsigned char now[256];
    char line[200];
    unsigned v;
    int i, n = 0;

    if (!log_path[0] || keys_vxd == INVALID_HANDLE_VALUE)
        return;
    for (i = 0; i < 256; i++) {
        if (!ec_byte((unsigned long)i, &v)) {
            cpu_log("EC memory: byte %02Xh could not be read", i);
            return;
        }
        now[i] = (unsigned char)v;
    }
    if (!have) {
        for (i = 0; i < 256; i += 16) {
            int j;
            n = wsprintfA(line, "EC %02X:", i);
            for (j = 0; j < 16; j++)
                n += wsprintfA(line + n, " %02X", now[i + j]);
            cpu_log("%s", line);
        }
    } else {
        for (i = 0; i < 256; i++) {
            if (now[i] == last[i])
                continue;
            if (!n)
                n = wsprintfA(line, "EC changed:");
            n += wsprintfA(line + n, " %02X:%02X>%02X", i, last[i], now[i]);
            if (n > 150) {
                cpu_log("%s", line);
                n = 0;
            }
        }
        if (n)
            cpu_log("%s", line);
    }
    memcpy(last, now, sizeof(last));
    have = 1;
}

static void battery_check(void)
{
    int level;
    battery_read();
    ec_log_memory();
    battery_tray_update(0);
    level = battery_warning(&bat, &bat_warned);
    if (level) {
        char text[160];
        wsprintfA(text, "The battery is at %d%%.\n\n%s", bat.percent,
                  level <= 5 ? "Save your work now and connect the power adapter: the computer will switch off "
                               "without warning when the battery is empty."
                             : "Connect the power adapter soon.");
        MessageBoxA(0, text, "Battery low", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
    }
}

/* ------------------------------------------------------------- readings */

static void log_start(void)
{
    cpu_log("Laptop Manager build " CPU_BUILD ": %.12s, CPUID 1 %08lX ecx %08lX edx %08lX, leaf 5 %08lX %08lX %08lX %08lX, "
            "leaf 6 %08lX %08lX %08lX %08lX", cur.vendor, cur.cpuid1_eax, cur.cpuid1_ecx, cur.cpuid1_edx,
            cur.cpuid5[0], cur.cpuid5[1], cur.cpuid5[2], cur.cpuid5[3],
            cur.cpuid6[0], cur.cpuid6[1], cur.cpuid6[2], cur.cpuid6[3]);
    cpu_log("W98CPU.VXD %lu: flags %02lX (Atom MSRs %s, SpeedStep %s%s%s, thermal sensor %s, APERF/MPERF %s, idle hook %s)",
            cur.version, cur.flags,
            cur.flags & W98CPU_F_ATOM ? "yes" : "no",
            cur.flags & W98CPU_F_EIST ? "yes" : "no",
            cur.flags & W98CPU_F_EIST_ENABLED ? ", enabled" : ", off",
            cur.flags & W98CPU_F_EIST_LOCKED ? ", locked" : "",
            cur.flags & W98CPU_F_DTS ? "yes" : "no",
            cur.flags & W98CPU_F_APERF ? "yes" : "no",
            cur.flags & W98CPU_F_IDLE_HOOKED ? "yes" : "no");
    cpu_log("PERF_STATUS %08lX:%08lX PERF_CTL %08lX MISC_ENABLE %08lX:%08lX THERM_STATUS %08lX CLOCK_MOD %08lX",
            cur.perf_status_hi, cur.perf_status_lo, cur.perf_ctl_lo, cur.misc_enable_hi, cur.misc_enable_lo,
            cur.therm_status, cur.clock_mod);
}

static void decide_speeds(unsigned long tsc_khz)
{
    cpu_speeds(cur.perf_status_hi, tsc_khz, &spd);
    cpu_log("TSC %lu kHz; high %u x, low %u x, bus %u kHz (%u.%02u / %u.%02u GHz): speed control %s",
            tsc_khz, spd.hi_ratio, spd.lo_ratio, spd.bus_khz,
            ghz100(spd.hi_ratio) / 100, ghz100(spd.hi_ratio) % 100,
            ghz100(spd.lo_ratio) / 100, ghz100(spd.lo_ratio) % 100,
            spd.ok ? "on" : "OFF (the reported speeds do not add up)");
}

/* the minute's summary */
static unsigned long min_busy_sum, min_secs, min_high_secs;
static int min_tmin = 999, min_tmax = -1;

static void tick(void)
{
    static int decided;
    DWORD now = GetTickCount();
    if (!vxd_info(&cur))
        return;
    if (!decided && now - start_ms >= 2000) {
        unsigned long dkc = kc(cur.tsc_lo, cur.tsc_hi) - start_tsc_kc;
        tsc_khz = (unsigned long)((unsigned long long)dkc * 1024 / (now - start_ms));
        decide_speeds(tsc_khz);
        decided = 1;
        /* now the deeper pause (the rate was measured with plain HLT) */
        vxd_set(W98CPU_SET_IDLE, idle_effective());
        cpu_log("idle: %s", idle_effective() == W98CPU_IDLE_C2 ? "deeper pause (C2)" : "pause (HLT)");
    }
    if (have_prev) {
        /* the interval by Windows' clock (the processor's counter need not run
           in every idle state); by the TSC until its rate is known */
        unsigned long dt = tsc_khz ? (unsigned long)((unsigned long long)(now - prev_ms) * tsc_khz / 1024)
                                   : kc(cur.tsc_lo, cur.tsc_hi) - kc(prev.tsc_lo, prev.tsc_hi);
        unsigned long dm = kc(cur.mperf_lo, cur.mperf_hi) - kc(prev.mperf_lo, prev.mperf_hi);
        busy_pm = cpu_busy(dt, dm, (cur.flags & W98CPU_F_APERF) != 0, cur.halted_kc - prev.halted_kc);
    }
    prev = cur;
    prev_ms = now;
    have_prev = 1;
    temp_c = cur.flags & W98CPU_F_DTS ? cpu_temp(cur.therm_status) : -1;
    if (mode == MODE_AUTO)
        cpu_auto_step(&autos, busy_pm);
    if (decided)
        apply_speed();
    tray_update(0);

    min_busy_sum += busy_pm;
    min_secs++;
    if (spd.ok && cpu_cur_ratio(cur.perf_status_lo) >= spd.hi_ratio)
        min_high_secs++;
    if (temp_c >= 0 && temp_c < min_tmin) min_tmin = temp_c;
    if (temp_c > min_tmax) min_tmax = temp_c;
    if (min_secs >= 60) {
        cpu_log("last minute: %lu%% busy, full speed %lu s, %d-%d C, idle waits %lu (HLT %lu, C2 %lu), "
                "mode %d, throttle %lu/8 (CLOCK_MOD %02lX)",
                (min_busy_sum / min_secs + 5) / 10, min_high_secs, min_tmin == 999 ? -1 : min_tmin, min_tmax,
                cur.idle_halts, cur.idle_waits[W98CPU_IDLE_HLT], cur.idle_waits[W98CPU_IDLE_C2],
                mode, cur.throttle, cur.clock_mod & 0x1F);
        min_busy_sum = min_secs = min_high_secs = 0;
        min_tmin = 999;
        min_tmax = -1;
    }
}

/* ------------------------------------------------------------- menu */

static void show_details(void)
{
    static const char *const names[MODE_LAST + 1] = { "Auto", "Eco", "Performance" };
    char t[300];
    wsprintfA(t, "Mode:\t\t%s", names[mode]);
    if (spd.ok)
        wsprintfA(t + lstrlenA(t), "\r\nSpeed:\t\t%u.%02u GHz", eff_ghz100() / 100, eff_ghz100() % 100);
    wsprintfA(t + lstrlenA(t), "\r\nLoad:\t\t%u%%", (busy_pm + 5) / 10);
    if (temp_c >= 0)
        wsprintfA(t + lstrlenA(t), "\r\nTemperature:\t%d C", temp_c);
    if (!spd.ok)
        lstrcatA(t, "\r\n\r\nThis processor does not offer a second speed.");
    if (!v2())
        lstrcatA(t, "\r\n\r\nRestart Windows to finish the update.");
    MessageBoxA(main_wnd, t, APP_NAME, MB_ICONINFORMATION);
}

static void set_mode(int m)
{
    mode = m;
    reg_set_dword("Mode", (DWORD)m);
    if (m == MODE_AUTO)
        autos.quiet_secs = 0;
    cpu_log("mode %d", m);
    apply_speed();
    tick();
}

/* ------------------------------------------------------------- the card drives */

/* The SD and Memory Stick slots are removable-disk drives to Windows (like a
 * ZIP drive), so their letters are in My Computer with or without a card.
 * Every CARD_EVERY seconds each slot is asked whether a card is in; an empty
 * one gets its bit in Explorer's own "hide these drives" setting (NoDrives),
 * and loses it when a card goes in. The setting is only written when that
 * changes. A hidden letter still exists: only My Computer and Explorer leave
 * it out. Only bits set here are ever cleared (they are remembered in
 * "HiddenDrives"), and all of them are cleared when Laptop Manager ends. */
#define REG_POLICY  "Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer"
#define CARD_EVERY  3           /* seconds */

static int hide_cards = 1;
static DWORD card_letters;      /* a bit per drive letter (A = 1) of the readers' disks */

/* the readers' disks: Enum\SCSI\RICOH...\<instance> */
#define MAX_CARDS 4
struct card {
    char key[300];              /* its Enum key */
    char name[24];              /* "SD card", "Memory Stick" */
    int cur;                    /* the letter it has now (CurrentDriveLetterAssignment), or 0 */
    int want;                   /* the letter reserved for it (UserDriveLetterAssignment), or 0 */
};

static int has_text(const char *hay, const char *needle)
{
    int n = lstrlenA(needle), left = lstrlenA(hay);
    for (; left >= n; hay++, left--)
        if (CompareStringA(LOCALE_SYSTEM_DEFAULT, NORM_IGNORECASE, hay, n, needle, n) == CSTR_EQUAL)
            return 1;
    return 0;
}

static int reg_letter(HKEY k, const char *value)
{
    char v[16];
    DWORD t, sz = sizeof(v);
    int c;
    v[0] = 0;
    if (RegQueryValueExA(k, value, 0, &t, (BYTE *)v, &sz) != ERROR_SUCCESS || t != REG_SZ)
        return 0;
    c = v[0] & ~0x20;
    return c >= 'A' && c <= 'Z' ? c : 0;
}

static int list_cards(struct card *out, int max)
{
    HKEY scsi, dev;
    char name[200], inst[200], desc[128];
    DWORD i, j;
    int n = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "Enum\\SCSI", 0, KEY_READ, &scsi) != ERROR_SUCCESS)
        return 0;
    for (i = 0; RegEnumKeyA(scsi, i, name, sizeof(name)) == ERROR_SUCCESS; i++) {
        char key[600];
        if (CompareStringA(LOCALE_SYSTEM_DEFAULT, NORM_IGNORECASE, name, 5, "RICOH", 5) != CSTR_EQUAL)
            continue;
        wsprintfA(key, "Enum\\SCSI\\%s", name);
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &dev) != ERROR_SUCCESS)
            continue;
        for (j = 0; n < max && RegEnumKeyA(dev, j, inst, sizeof(inst)) == ERROR_SUCCESS; j++) {
            HKEY k;
            DWORD t, sz = sizeof(desc);
            struct card *c = &out[n];
            if (lstrlenA(name) + lstrlenA(inst) + 12 >= (int)sizeof(c->key))
                continue;
            wsprintfA(c->key, "Enum\\SCSI\\%s\\%s", name, inst);
            if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, c->key, 0, KEY_READ, &k) != ERROR_SUCCESS)
                continue;
            desc[0] = 0;
            if (RegQueryValueExA(k, "DeviceDesc", 0, &t, (BYTE *)desc, &sz) != ERROR_SUCCESS || t != REG_SZ)
                desc[0] = 0;
            lstrcpyA(c->name, has_text(desc, "Memory Stick") || has_text(desc, "MemoryStick") ||
                              has_text(name, "MEMORY") ? "Memory Stick"
                            : has_text(desc, "SD") || has_text(name, "SD_") ? "SD card" : "Card");
            c->cur = reg_letter(k, "CurrentDriveLetterAssignment");
            c->want = reg_letter(k, "UserDriveLetterAssignment");
            RegCloseKey(k);
            n++;
        }
        RegCloseKey(dev);
    }
    RegCloseKey(scsi);
    return n;
}

/* a bit per drive letter (A = 1) the readers' disks have now */
static DWORD find_card_letters(void)
{
    struct card c[MAX_CARDS];
    int i, n = list_cards(c, MAX_CARDS);
    DWORD bits = 0;
    for (i = 0; i < n; i++) {
        char root[4];
        root[0] = (char)c[i].cur; root[1] = ':'; root[2] = '\\'; root[3] = 0;
        if (c[i].cur >= 'C' && GetDriveTypeA(root) == DRIVE_REMOVABLE)
            bits |= 1u << (c[i].cur - 'A');
    }
    return bits;
}

/* A card drive's letter: what Device Manager > the drive > Settings >
 * "Reserved drive letters" writes (start and end letter the same). Windows
 * gives the drive that letter when it starts. */
static void card_set_letter(const struct card *c, int letter)
{
    HKEY k;
    char v[3], msg[200];
    v[0] = v[1] = (char)letter;
    v[2] = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, c->key, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS)
        return;
    RegSetValueExA(k, "UserDriveLetterAssignment", 0, REG_SZ, (const BYTE *)v, 3);
    RegCloseKey(k);
    if (letter == c->cur)
        return;
    wsprintfA(msg, "The %s will be drive %c: after Windows restarts.", c->name, letter);
    MessageBoxA(main_wnd, msg, APP_NAME, MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
}

/* is a card in? Asked without Windows' "drive is not ready" box. Only a plain
 * "not ready" counts as empty: a card Windows cannot read stays visible. */
static int card_in(int letter, DWORD *err)
{
    char root[4];
    UINT old;
    BOOL ok;
    root[0] = (char)letter; root[1] = ':'; root[2] = '\\'; root[3] = 0;
    old = SetErrorMode(SEM_FAILCRITICALERRORS);
    ok = GetVolumeInformationA(root, 0, 0, 0, 0, 0, 0, 0);
    *err = ok ? 0 : GetLastError();
    SetErrorMode(old);
    return ok || *err != ERROR_NOT_READY;
}

/* sets and clears bits in NoDrives and tells Explorer; hide and show are bit
 * masks of drive letters */
static void nodrives_change(DWORD hide, DWORD show)
{
    HKEY k;
    DWORD cur_v = 0, t = REG_DWORD, sz = sizeof(cur_v), ours = reg_dword("HiddenDrives", 0), v, changed, res;
    int c;
    if (!hide && !(show & ours))
        return;                     /* nothing to do: the registry is not touched */
    if (RegCreateKeyA(HKEY_CURRENT_USER, REG_POLICY, &k) != ERROR_SUCCESS)
        return;
    /* poledit writes a DWORD, TweakUI four bytes of binary: kept as found */
    if (RegQueryValueExA(k, "NoDrives", 0, &t, (BYTE *)&cur_v, &sz) != ERROR_SUCCESS || sz != 4 ||
        (t != REG_DWORD && t != REG_BINARY)) {
        cur_v = 0;
        t = REG_DWORD;
    }
    hide &= ~(cur_v & ~ours);       /* hidden by the user: not ours, never shown again by us */
    show &= ours;
    v = (cur_v | hide) & ~show;
    changed = v ^ cur_v;
    if (changed && v)
        RegSetValueExA(k, "NoDrives", 0, t, (const BYTE *)&v, 4);
    else if (changed)
        RegDeleteValueA(k, "NoDrives");         /* nothing hidden: as if never set */
    RegCloseKey(k);
    ours = (ours | hide) & ~show;
    if (ours != reg_dword("HiddenDrives", 0))
        reg_set_dword("HiddenDrives", ours);
    if (!changed)
        return;
    /* Explorer keeps the setting in memory: this makes it read it again */
    SendMessageTimeoutA(HWND_BROADCAST, WM_SETTINGCHANGE, 0, (LPARAM)"Policy", SMTO_ABORTIFHUNG, 1000, &res);
    for (c = 0; c < 26; c++)
        if (changed & (1u << c)) {
            char root[4];
            root[0] = (char)('A' + c); root[1] = ':'; root[2] = '\\'; root[3] = 0;
            SHChangeNotify((v & (1u << c)) ? SHCNE_DRIVEREMOVED : SHCNE_DRIVEADD, SHCNF_PATHA, root, 0);
        }
}

static void cards_show_all(void)
{
    nodrives_change(0, reg_dword("HiddenDrives", 0));
}

static void cards_check(void)
{
    static DWORD last_state = 0xFFFFFFFFu;
    static int rescan;
    DWORD hide = 0, show = 0, err;
    int c;
    if (!hide_cards) {
        cards_show_all();
        return;
    }
    if (rescan-- <= 0) {            /* a card's disk can get its letter later */
        card_letters = find_card_letters();
        rescan = 20;
    }
    for (c = 2; c < 26; c++) {
        DWORD bit = 1u << c;
        if (!(card_letters & bit))
            continue;
        if (card_in('A' + c, &err))
            show |= bit;
        else
            hide |= bit;
        if (((last_state ^ hide) & bit) || last_state == 0xFFFFFFFFu)
            cpu_log("card drive %c: %s (error %lu)", 'A' + c, (hide & bit) ? "empty, hidden" : "card in, shown", err);
    }
    last_state = hide;
    show |= reg_dword("HiddenDrives", 0) & ~card_letters;   /* a letter that is no reader's any more */
    nodrives_change(hide, show);
}

static void set_hide_cards(int on)
{
    hide_cards = on;
    reg_set_dword("HideCards", (DWORD)on);
    cards_check();
}

/* ---- FnKeys' "NeedFn" setting (HKCU\Software\FnKeys), shown in our menu */

#define FNKEYS_REG    "Software\\FnKeys"
#define WM_VK_RELOAD    (WM_APP + 4)        /* programs/fnkeys/fnhook.h: read the settings again */

static int keys_need_fn(void)
{
    HKEY k;
    DWORD v = 1, t, sz = sizeof(v);
    if (RegOpenKeyExA(HKEY_CURRENT_USER, FNKEYS_REG, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, "NeedFn", 0, &t, (BYTE *)&v, &sz) != ERROR_SUCCESS || t != REG_DWORD)
            v = 1;
        RegCloseKey(k);
    }
    return v != 0;
}

static void keys_set_need_fn(int on)
{
    HKEY k;
    DWORD v = on ? 1 : 0;
    HWND w = FindWindowA("FnKeysMain", 0);
    if (RegCreateKeyA(HKEY_CURRENT_USER, FNKEYS_REG, &k) == ERROR_SUCCESS) {
        RegSetValueExA(k, "NeedFn", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
        RegCloseKey(k);
    }
    if (w)
        PostMessageA(w, WM_VK_RELOAD, 0, 0);
}

static void tray_menu(void)
{
    HMENU m = CreatePopupMenu();
    POINT pt;
    int cmd, i, ncards;
    char t[80];
    static struct card cards[MAX_CARDS];
    UINT sp = spd.ok ? 0 : MF_GRAYED;
    unsigned lo = ghz100(spd.lo_ratio);
    AppendMenuA(m, MF_STRING | sp | (mode == MODE_AUTO ? MF_CHECKED : 0), IDM_MODE + MODE_AUTO,
                "&Auto: full speed only while busy");
    wsprintfA(t, "&Eco: always %u.%02u GHz", lo / 100, lo % 100);
    AppendMenuA(m, MF_STRING | sp | (mode == MODE_ECO ? MF_CHECKED : 0), IDM_MODE + MODE_ECO, spd.ok ? t : "&Eco");
    wsprintfA(t, "&Performance: always %u.%02u GHz", ghz100(spd.hi_ratio) / 100, ghz100(spd.hi_ratio) % 100);
    AppendMenuA(m, MF_STRING | sp | (mode == MODE_PERF ? MF_CHECKED : 0), IDM_MODE + MODE_PERF, spd.ok ? t : "&Performance");
    AppendMenuA(m, MF_SEPARATOR, 0, 0);
    /* FnKeys' setting (it has no icon of its own): "Fn Lock" not ticked = the
       volume and brightness keys need Fn, as printed on the keyboard; ticked =
       F2 ... F6 do it alone and Fn + key types the F key (its "NeedFn" is 0) */
    AppendMenuA(m, MF_STRING | (keys_need_fn() ? 0 : MF_CHECKED) | (FindWindowA("FnKeysMain", 0) ? 0 : MF_GRAYED),
                IDM_NEEDFN, "Fn &Lock");
    AppendMenuA(m, MF_STRING | (show_battery ? MF_CHECKED : 0), IDM_SHOWBAT, "Show &battery");
    AppendMenuA(m, MF_STRING | (hide_cards ? MF_CHECKED : 0), IDM_HIDECARDS, "&Hide empty card drives");
    ncards = list_cards(cards, MAX_CARDS);
    for (i = 0; i < ncards; i++) {
        /* a letter for each card drive: free ones, and its own */
        HMENU sub = CreatePopupMenu();
        DWORD used = GetLogicalDrives();
        int c, j, sel = cards[i].want ? cards[i].want : cards[i].cur;
        for (j = 0; j < ncards; j++)
            if (j != i && cards[j].want)
                used |= 1u << (cards[j].want - 'A');    /* the other reader's, even before the restart */
        for (c = 'D'; c <= 'Z'; c++) {
            if ((used & (1u << (c - 'A'))) && c != cards[i].cur && c != sel)
                continue;
            wsprintfA(t, "%c:", c);
            AppendMenuA(sub, MF_STRING | (c == sel ? MF_CHECKED : 0), IDM_LETTER + i * 32 + (c - 'A'), t);
        }
        if (cards[i].want && cards[i].want != cards[i].cur && cards[i].cur)
            wsprintfA(t, "%s drive letter (%c: now, %c: after a restart)", cards[i].name, cards[i].cur, cards[i].want);
        else if (sel)
            wsprintfA(t, "%s drive letter (%c:)", cards[i].name, sel);
        else
            wsprintfA(t, "%s drive letter", cards[i].name);
        AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, t);
    }
    AppendMenuA(m, MF_SEPARATOR, 0, 0);
    AppendMenuA(m, MF_STRING, IDM_DETAILS, "&Details...");
    AppendMenuA(m, MF_SEPARATOR, 0, 0);
    AppendMenuA(m, MF_STRING, IDM_EXIT, "E&xit (back to full speed)");
    GetCursorPos(&pt);
    SetForegroundWindow(main_wnd);
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, main_wnd, 0);
    PostMessageA(main_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd >= IDM_MODE && cmd <= IDM_MODE + MODE_LAST)
        set_mode(cmd - IDM_MODE);
    else if (cmd == IDM_NEEDFN)
        keys_set_need_fn(!keys_need_fn());
    else if (cmd == IDM_HIDECARDS)
        set_hide_cards(!hide_cards);
    else if (cmd == IDM_SHOWBAT) {
        show_battery = !show_battery;
        reg_set_dword("ShowBattery", (DWORD)show_battery);
        battery_tray_update(0);
    }
    else if (cmd >= IDM_LETTER && cmd < IDM_LETTER + ncards * 32)
        card_set_letter(&cards[(cmd - IDM_LETTER) / 32], 'A' + (cmd - IDM_LETTER) % 32);
    else if (cmd == IDM_DETAILS)
        show_details();
    else if (cmd == IDM_EXIT)
        DestroyWindow(main_wnd);
}

static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == taskbar_created_msg && m != 0) {
        tray_update(1);             /* Explorer restarted */
        battery_tray_update(1);
        return 0;
    }
    switch (m) {
    case WM_TRAY:
        if (w == BAT_TRAY_ID)       /* the battery's icon: its tooltip says it all */
            return 0;
        if (l == WM_LBUTTONUP && cur.version)
            show_details();
        else if (l == WM_RBUTTONUP && cur.version)
            tray_menu();
        return 0;
    case WM_TIMER: {
        static int n;
        if (n % BAT_EVERY == 0)
            battery_check();
        if (n++ % CARD_EVERY == 0)
            cards_check();
        tick();
        return 0;
    }
    case WM_ENDSESSION:
        if (w)
            cards_show_all();       /* not left hidden if we do not start with Windows next time */
        return 0;
    case WM_DESTROY:
        KillTimer(h, TICK_TIMER);
        cards_show_all();
        if (v2() && vxd != INVALID_HANDLE_VALUE)
            vxd_set(W98CPU_SET_THROTTLE, 0);
        if (spd.ok && vxd != INVALID_HANDLE_VALUE)
            vxd_set(W98CPU_SET_PERF, spd.hfm);  /* leave the processor at full speed */
        cpu_log("exit");
        battery_tray_remove();
        if (keys_vxd != INVALID_HANDLE_VALUE)
            CloseHandle(keys_vxd);
        tray_remove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev_inst, LPSTR cmdline, int show)
{
    MSG msg;
    WNDCLASSEXA wc;
    (void)prev_inst; (void)cmdline; (void)show;
    hinst = inst;
    CreateMutexA(0, TRUE, "LaptopManager.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;                   /* already in the tray */
    log_init();
    mode = (int)reg_dword("Mode", MODE_AUTO);
    if (mode < MODE_AUTO || mode > MODE_LAST)
        mode = MODE_AUTO;
    hide_cards = reg_dword("HideCards", 1) != 0;
    show_battery = reg_dword("ShowBattery", 1) != 0;
    taskbar_created_msg = RegisterWindowMessageA("TaskbarCreated");

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    wc.lpszClassName = "LaptopManagerMain";
    RegisterClassExA(&wc);
    main_wnd = CreateWindowExA(0, "LaptopManagerMain", APP_NAME, WS_OVERLAPPED, 0, 0, 0, 0, 0, 0, inst, 0);

    if (vxd_load()) {
        log_start();
        /* plain HLT while the clock rate is measured; the deeper pause after */
        vxd_set(W98CPU_SET_IDLE, W98CPU_IDLE_HLT);
        start_tsc_kc = kc(cur.tsc_lo, cur.tsc_hi);
        start_ms = GetTickCount();
        SetTimer(main_wnd, TICK_TIMER, 1000, 0);
    } else {
        ZeroMemory(&cur, sizeof(cur));
        lstrcpyA(status_text, "CPU: W98CPU.VXD could not be loaded");
        SetTimer(main_wnd, TICK_TIMER, 1000, 0);    /* the card drives are still looked after */
    }
    tray_update(1);

    while (GetMessageA(&msg, 0, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (cur_icon)
        DestroyIcon(cur_icon);
    if (bat_icon)
        DestroyIcon(bat_icon);
    return 0;
}
