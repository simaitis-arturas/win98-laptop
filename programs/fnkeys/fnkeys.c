/* fnkeys.c - FNKEYS.EXE: a laptop's Fn keys on Windows 98 (no ACPI).
 * ANSI Win32, no C runtime, no window or tray icon of its own. The keys'
 * codes, the embedded controller's bytes and the brightness levels are the
 * machine's (machine.h); on the VAIO:
 *
 *   Fn+F2 / F3 / F4   mute, volume down, volume up: the keyboard sends
 *                     extended scan codes; FNHOOK.DLL catches them and
 *                     FNKEYS sets the mixer's speaker volume and mute.
 *   Fn+F5 / F6        brightness down / up: with the embedded controller's
 *                     hotkey reporting switched on, they arrive as its
 *                     hotkey event with the key in HKDA; W98KEYS.VXD takes
 *                     them (polled every timer tick) and sets LBB, the
 *                     graphics chip's backlight scale, in the machine's
 *                     steps. The level is kept in the registry and set
 *                     again at the next start.
 *
 * A small black bar near the bottom of the screen shows each change (not over
 * full-screen programs). fnkeys.log (next to the exe) records the start
 * and every key. Exit (WM_CLOSE, Windows shutting down) unhooks and puts the
 * EC's hotkey reporting back as it was, so Fn+F5 / F6 are F5 / F6 again. */
#include <windows.h>
#include <mmsystem.h>
#include <stdarg.h>
#include "w98keys_api.h"
#include "hklogic.h"
#include "fnhook.h"

#define VK_BUILD        "1"
#define REG_APP         "Software\\FnKeys"
#define POLL_TIMER      1
#define CHECK_TIMER     2
#define OSD_TIMER       3
#define POLL_MS         40
#define CHECK_MS        5000
#define OSD_MS          1500
#define OSD_W           232
#define OSD_H           46

static HINSTANCE hinst;
static HWND main_wnd, osd_wnd;
static HANDLE vxd = INVALID_HANDLE_VALUE;
static HMODULE hook_dll;
static HHOOK hook;
static int ec_on, have_lbb, level = HK_LEVEL_BOOT;
static int need_fn = 1;                     /* 0: F2 ... F6 work without Fn (setting "NeedFn", Laptop Manager's menu) */
static vk_mode_fn hook_mode;
static vk_pass_fn hook_pass;
static unsigned long ec_d4, ec_d6;          /* as found, put back on exit */
static unsigned seen_logged, events_logged, timeouts, resets_logged;

/* ------------------------------------------------------------- log */

static char log_path[MAX_PATH];

static void vk_log(const char *fmt, ...)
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

static void exe_dir_file(char *path, const char *name)
{
    int i;
    GetModuleFileNameA(0, path, MAX_PATH);
    for (i = lstrlenA(path); i > 0 && path[i - 1] != '\\'; i--)
        ;
    lstrcpyA(path + i, name);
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
    if (!log_wanted())
        return;                     /* log_path stays empty: nothing is written */
    exe_dir_file(log_path, "fnkeys.log");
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
    if (RegOpenKeyExA(HKEY_CURRENT_USER, REG_APP, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, name, 0, &t, (BYTE *)&v, &sz) != ERROR_SUCCESS || t != REG_DWORD)
            v = def;
        RegCloseKey(k);
    }
    return v;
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

/* returns W98KEYS_* status (W98KEYS_TIMEOUT also when the call fails) */
static unsigned long vxd_req(unsigned long op, unsigned long addr, unsigned long value, W98KEYS_REQ *out)
{
    W98KEYS_REQ r;
    DWORD got = 0;
    r.op = op;
    r.addr = addr;
    r.value = value;
    r.status = W98KEYS_TIMEOUT;
    r.result = 0;
    if (!DeviceIoControl(vxd, W98KEYS_IOCTL, &r, sizeof(r), &r, sizeof(r), &got, 0) || got < sizeof(r))
        r.status = W98KEYS_TIMEOUT;
    if (out)
        *out = r;
    return r.status;
}

static int vxd_load(void)
{
    char path[MAX_PATH + 8], dev[MAX_PATH + 16];
    W98KEYS_REQ r;
    int i = (int)GetSystemDirectoryA(path, MAX_PATH);
    /* installed in the Windows SYSTEM folder; otherwise next to the exe */
    if (i > 0 && i < MAX_PATH - 12) {
        lstrcpyA(path + i, path[i - 1] == '\\' ? "W98KEYS.VXD" : "\\W98KEYS.VXD");
        if (GetFileAttributesA(path) == 0xFFFFFFFF)
            i = 0;
    } else
        i = 0;
    if (!i)
        exe_dir_file(path, "W98KEYS.VXD");
    wsprintfA(dev, "\\\\.\\%s", path);
    vxd = CreateFileA(dev, 0, 0, 0, OPEN_EXISTING, 0, 0);
    if (vxd == INVALID_HANDLE_VALUE) {
        vk_log("CreateFile(%s) failed, error %lu", dev, GetLastError());
        return 0;
    }
    if (vxd_req(W98KEYS_OP_VERSION, 0, 0, &r) != W98KEYS_OK) {
        vk_log("W98KEYS.VXD does not answer");
        return 0;
    }
    vk_log("W98KEYS.VXD version %lu", r.value);
    return 1;
}

/* ------------------------------------------------------------- EC hotkeys */

static int ec_byte(unsigned long addr, unsigned long *v)
{
    W98KEYS_REQ r;
    if (vxd_req(W98KEYS_OP_EC_READ, addr, 0, &r) != W98KEYS_OK)
        return 0;
    *v = r.value;
    return 1;
}

/* switch the EC's hotkey reporting on; quiet = only log when it had to */
static void ec_enable(int quiet)
{
    unsigned long d4, d6;
    if (!ec_byte(MACHINE_EC_ENHK, &d4) || !ec_byte(MACHINE_EC_ENCR, &d6)) {
        if (!quiet)
            vk_log("EC: no answer, Fn+F5 / F6 stay F5 / F6");
        return;
    }
    if (!ec_on) {
        ec_d4 = d4;
        ec_d6 = d6;
    }
    if ((d4 & MACHINE_EC_ENHK_BITS) == MACHINE_EC_ENHK_BITS && (d6 & MACHINE_EC_ENCR_BITS) == MACHINE_EC_ENCR_BITS) {
        if (!ec_on)
            vk_log("EC hotkey reporting already on (D4 %02lX, D6 %02lX)", d4, d6);
        ec_on = 1;
        return;
    }
    if (vxd_req(W98KEYS_OP_EC_WRITE, MACHINE_EC_ENCR, d6 | MACHINE_EC_ENCR_BITS, 0) != W98KEYS_OK ||
        vxd_req(W98KEYS_OP_EC_WRITE, MACHINE_EC_ENHK, d4 | MACHINE_EC_ENHK_BITS, 0) != W98KEYS_OK) {
        vk_log("EC: could not switch hotkey reporting on");
        return;
    }
    ec_byte(MACHINE_EC_ENHK, &d4);
    ec_byte(MACHINE_EC_ENCR, &d6);
    vk_log("EC hotkey reporting %s: D4 %02lX, D6 %02lX", ec_on ? "was off again, back on" : "on", d4, d6);
    ec_on = 1;
}

static void ec_restore(void)
{
    if (!ec_on)
        return;
    vxd_req(W98KEYS_OP_EC_WRITE, MACHINE_EC_ENHK, ec_d4, 0);
    vxd_req(W98KEYS_OP_EC_WRITE, MACHINE_EC_ENCR, ec_d6, 0);
    ec_on = 0;
    vk_log("EC hotkey reporting put back (D4 %02lX, D6 %02lX)", ec_d4, ec_d6);
}

/* ------------------------------------------------------------- on-screen bar */

static char osd_title[32];
static unsigned osd_bars, osd_max;

/* a full-screen program (a game, a DirectX benchmark) in front: no bar */
static int fullscreen_in_front(void)
{
    HWND f = GetForegroundWindow();
    RECT r;
    char cls[16];
    if (!f || !GetWindowRect(f, &r))
        return 0;
    if (GetClassNameA(f, cls, sizeof(cls)) && (!lstrcmpA(cls, "Progman") || !lstrcmpA(cls, "WorkerW")))
        return 0;
    return r.left <= 0 && r.top <= 0 && r.right >= GetSystemMetrics(SM_CXSCREEN) &&
           r.bottom >= GetSystemMetrics(SM_CYSCREEN) && !(GetWindowLongA(f, GWL_STYLE) & WS_CAPTION);
}

static void osd_show(const char *title, unsigned bars, unsigned max)
{
    RECT wa;
    if (fullscreen_in_front())
        return;
    lstrcpynA(osd_title, title, sizeof(osd_title));
    osd_bars = bars;
    osd_max = max;
    if (!osd_wnd)
        osd_wnd = CreateWindowExA(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, "FnKeysOsd", "", WS_POPUP,
                                  0, 0, OSD_W, OSD_H, 0, 0, hinst, 0);
    if (!osd_wnd)
        return;
    if (!SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0))
        SetRect(&wa, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    SetWindowPos(osd_wnd, HWND_TOPMOST, (wa.left + wa.right - OSD_W) / 2, wa.bottom - OSD_H - 48,
                 OSD_W, OSD_H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(osd_wnd, 0, TRUE);
    UpdateWindow(osd_wnd);
    SetTimer(main_wnd, OSD_TIMER, OSD_MS, 0);
}

static void osd_paint(HWND w)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    RECT r;
    HGDIOBJ old_font;
    unsigned i, bw;
    GetClientRect(w, &r);
    FillRect(dc, &r, (HBRUSH)GetStockObject(BLACK_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    old_font = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    TextOutA(dc, 10, 5, osd_title, lstrlenA(osd_title));
    SelectObject(dc, old_font);
    if (osd_max) {
        bw = (OSD_W - 20) / osd_max;
        for (i = 0; i < osd_max; i++) {
            RECT b;
            SetRect(&b, 10 + (int)(i * bw), 24, 10 + (int)(i * bw + bw) - 2, OSD_H - 8);
            FillRect(dc, &b, (HBRUSH)GetStockObject(i < osd_bars ? WHITE_BRUSH : DKGRAY_BRUSH));
        }
    }
    EndPaint(w, &ps);
}

static LRESULT CALLBACK osd_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_PAINT) {
        osd_paint(w);
        return 0;
    }
    if (m == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    return DefWindowProcA(w, m, wp, lp);
}

/* ------------------------------------------------------------- brightness */

static void brightness_apply(int show)
{
    W98KEYS_REQ r;
    char t[32];
    if (!have_lbb)
        return;
    if (vxd_req(W98KEYS_OP_LBB_SET, 0, hk_lbb[level], &r) != W98KEYS_OK) {
        vk_log("brightness %d: LBB %02X refused", level, hk_lbb[level]);
        return;
    }
    if (show) {
        wsprintfA(t, "Brightness %d", level + 1);
        osd_show(t, (unsigned)level + 1, HK_LEVELS);
    }
}

static void brightness_init(void)
{
    W98KEYS_REQ r;
    DWORD saved;
    if (vxd_req(W98KEYS_OP_LBB_GET, 0, 0, &r) != W98KEYS_OK) {
        vk_log("backlight: LBB not available (not the 945GSE graphics?)");
        return;
    }
    have_lbb = 1;
    saved = reg_dword("Brightness", 0xFFFFFFFF);
    level = saved < HK_LEVELS ? (int)saved : hk_level_near(r.value);
    vk_log("backlight: LBB %02lX at start; level %d %s", r.value, level + 1,
           saved < HK_LEVELS ? "(saved)" : "(nearest)");
    brightness_apply(0);
}

static void brightness_key(int action)
{
    int was = level;
    level = hk_level_step(level, action);
    brightness_apply(1);
    if (level != was)
        reg_set_dword("Brightness", (DWORD)level);
    vk_log("Fn+%s: brightness %d (LBB %02X)", action == HK_BRIGHT_UP ? "F6" : "F5", level + 1, hk_lbb[level]);
}

/* ------------------------------------------------------------- volume */

static HMIXER mx;
static int have_vol, have_mute;
static DWORD vol_id, mute_id, vol_min, vol_max = 0xFFFF;
static DWORD wave_saved;            /* no mixer: waveOut volume before muting */
static int wave_muted;

static int mixer_find(DWORD line, DWORD type, MIXERCONTROLA *mc)
{
    MIXERLINECONTROLSA lc;
    ZeroMemory(&lc, sizeof(lc));
    ZeroMemory(mc, sizeof(*mc));
    lc.cbStruct = sizeof(lc);
    lc.dwLineID = line;
    lc.dwControlType = type;
    lc.cControls = 1;
    lc.cbmxctrl = sizeof(*mc);
    lc.pamxctrl = mc;
    return mixerGetLineControlsA((HMIXEROBJ)mx, &lc, MIXER_GETLINECONTROLSF_ONEBYTYPE) == MMSYSERR_NOERROR;
}

static void mixer_init(void)
{
    MIXERLINEA ml;
    MIXERCONTROLA mc;
    MMRESULT e;
    if ((e = mixerOpen(&mx, 0, 0, 0, MIXER_OBJECTF_MIXER)) != MMSYSERR_NOERROR) {
        vk_log("volume: no mixer (error %u), using the wave volume", e);
        mx = 0;
        return;
    }
    ZeroMemory(&ml, sizeof(ml));
    ml.cbStruct = sizeof(ml);
    ml.dwComponentType = MIXERLINE_COMPONENTTYPE_DST_SPEAKERS;
    if (mixerGetLineInfoA((HMIXEROBJ)mx, &ml, MIXER_GETLINEINFOF_COMPONENTTYPE) != MMSYSERR_NOERROR) {
        vk_log("volume: mixer has no speaker line, using the wave volume");
        return;
    }
    if (mixer_find(ml.dwLineID, MIXERCONTROL_CONTROLTYPE_VOLUME, &mc)) {
        have_vol = 1;
        vol_id = mc.dwControlID;
        vol_min = mc.Bounds.dwMinimum;
        vol_max = mc.Bounds.dwMaximum;
    }
    if (mixer_find(ml.dwLineID, MIXERCONTROL_CONTROLTYPE_MUTE, &mc)) {
        have_mute = 1;
        mute_id = mc.dwControlID;
    }
    vk_log("volume: mixer line \"%s\", volume %s (%lu-%lu), mute %s", ml.szName,
           have_vol ? "yes" : "no", vol_min, vol_max, have_mute ? "yes" : "no");
}

static int mixer_value(DWORD id, DWORD *v, int set)
{
    MIXERCONTROLDETAILS d;
    MIXERCONTROLDETAILS_UNSIGNED u;
    ZeroMemory(&d, sizeof(d));
    d.cbStruct = sizeof(d);
    d.dwControlID = id;
    d.cChannels = 1;                /* the same for every channel */
    d.cbDetails = sizeof(u);
    d.paDetails = &u;
    if (set) {
        u.dwValue = *v;
        return mixerSetControlDetails((HMIXEROBJ)mx, &d, MIXER_SETCONTROLDETAILSF_VALUE) == MMSYSERR_NOERROR;
    }
    if (mixerGetControlDetailsA((HMIXEROBJ)mx, &d, MIXER_GETCONTROLDETAILSF_VALUE) != MMSYSERR_NOERROR)
        return 0;
    *v = u.dwValue;
    return 1;
}

static int muted(void)
{
    DWORD m = 0;
    if (have_mute)
        return mixer_value(mute_id, &m, 0) && m;
    return wave_muted;
}

static void set_muted(int on)
{
    DWORD m = (DWORD)on;
    if (have_mute) {
        mixer_value(mute_id, &m, 1);
        return;
    }
    if (on && !wave_muted) {        /* no mute control: volume 0, remembered */
        waveOutGetVolume(0, &wave_saved);
        waveOutSetVolume(0, 0);
    } else if (!on && wave_muted)
        waveOutSetVolume(0, wave_saved);
    wave_muted = on;
}

static void volume_key(int action)
{
    DWORD v = 0;
    unsigned long nv;
    char t[32];
    if (action == HK_MUTE) {
        int m = !muted();
        set_muted(m);
        vk_log("Fn+F2: %s", m ? "muted" : "sound on");
        if (have_vol && mixer_value(vol_id, &v, 0))
            osd_show(m ? "Muted" : "Volume", m ? 0 : hk_vol_bars(v, vol_min, vol_max), 16);
        else
            osd_show(m ? "Muted" : "Sound on", 0, 0);
        return;
    }
    if (muted())
        set_muted(0);               /* volume keys bring the sound back */
    if (have_vol) {
        if (!mixer_value(vol_id, &v, 0))
            v = vol_min;
        nv = hk_vol_step(v, vol_min, vol_max, action == HK_VOL_UP);
        v = nv;
        mixer_value(vol_id, &v, 1);
        mixer_value(vol_id, &v, 0);
    } else {
        DWORD w = 0;
        waveOutGetVolume(0, &w);
        nv = hk_vol_step(w & 0xFFFF, 0, 0xFFFF, action == HK_VOL_UP);
        waveOutSetVolume(0, (DWORD)(nv | (nv << 16)));
        v = nv;
    }
    wsprintfA(t, "Volume");
    osd_show(t, hk_vol_bars(v, have_vol ? vol_min : 0, have_vol ? vol_max : 0xFFFF), 16);
    vk_log("Fn+%s: volume %lu", action == HK_VOL_UP ? "F4" : "F3", v);
}

/* ------------------------------------------------------------- hook */

static void hook_install(void)
{
    char path[MAX_PATH];
    vk_keyproc_fn proc;
    vk_set_fn set;
    exe_dir_file(path, "FNHOOK.DLL");
    hook_dll = LoadLibraryA(path);
    if (!hook_dll) {
        vk_log("%s: not loaded (error %lu), volume keys off", path, GetLastError());
        return;
    }
    proc = (vk_keyproc_fn)(void *)GetProcAddress(hook_dll, "vk_keyproc");
    set = (vk_set_fn)(void *)GetProcAddress(hook_dll, "vk_set");
    if (!proc || !set) {
        vk_log("FNHOOK.DLL: entry points missing");
        return;
    }
    set(0, main_wnd);
    hook = SetWindowsHookExA(WH_KEYBOARD, (HOOKPROC)proc, hook_dll, 0);
    if (!hook) {
        vk_log("keyboard hook failed, error %lu", GetLastError());
        return;
    }
    set(hook, main_wnd);
    hook_mode = (vk_mode_fn)(void *)GetProcAddress(hook_dll, "vk_mode");
    hook_pass = (vk_pass_fn)(void *)GetProcAddress(hook_dll, "vk_pass_keys");
    vk_log("keyboard hook on");
}

/* the "NeedFn" setting: with Fn (the keyboard's own way), or F2 ... F6 alone */
static void mode_apply(void)
{
    need_fn = reg_dword("NeedFn", 1) != 0;
    if (!hook_mode || !hook_pass)
        need_fn = 1;                        /* an older FNHOOK.DLL still loaded */
    if (hook_mode)
        hook_mode(!need_fn);
    vk_log(need_fn ? "keys: with Fn" : "keys: F2 ... F6 without Fn (Fn + key types the F key)");
}

/* without Fn, Fn + F2 ... F6 is how the plain F key is typed: type it */
static void type_fkey(int action)
{
    int f = hk_action_fkey(action);
    if (!f || !hook_pass)
        return;
    hook_pass(2);                           /* its down and up go past the hook */
    keybd_event((BYTE)(VK_F1 + f - 1), (BYTE)(0x3A + f), 0, 0);
    keybd_event((BYTE)(VK_F1 + f - 1), (BYTE)(0x3A + f), KEYEVENTF_KEYUP, 0);
}

static void hook_remove(void)
{
    if (hook) {
        UnhookWindowsHookEx(hook);
        hook = 0;
    }
}

/* ------------------------------------------------------------- timers */

static void poll(void)
{
    W98KEYS_REQ r;
    int n;
    for (n = 0; n < 8; n++) {       /* events queued since the last tick */
        unsigned long st = vxd_req(W98KEYS_OP_POLL, 0, 0, &r);
        if (st != W98KEYS_OK) {
            if (timeouts++ < 20)
                vk_log("EC: no answer while taking an event (status %02lX)", r.result);
            return;
        }
        if (!r.value)
            return;
        if (r.value == MACHINE_EC_HOTKEY_EVENT) {
            int a = hk_ec_action(r.addr);       /* Fn + F5 / F6 */
            if (a && need_fn)
                brightness_key(a);
            else if (a)
                type_fkey(a);
        } else if (events_logged++ < 50)
            vk_log("EC event %02lX", r.value);
    }
}

static void check(void)
{
    W98KEYS_REQ r;
    ec_enable(1);
    /* the BIOS sets the backlight again after a suspend or a lid close */
    if (have_lbb && vxd_req(W98KEYS_OP_LBB_GET, 0, 0, &r) == W98KEYS_OK && r.value != hk_lbb[level]) {
        if (resets_logged++ < 20)
            vk_log("backlight LBB was set to %02lX: back to level %d", r.value, level + 1);
        brightness_apply(0);
    }
}

/* ------------------------------------------------------------- window */

static void shutdown_keys(void)
{
    KillTimer(main_wnd, POLL_TIMER);
    KillTimer(main_wnd, CHECK_TIMER);
    hook_remove();
    ec_restore();
}

static LRESULT CALLBACK main_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_TIMER:
        if (wp == POLL_TIMER)
            poll();
        else if (wp == CHECK_TIMER)
            check();
        else if (wp == OSD_TIMER) {
            KillTimer(w, OSD_TIMER);
            if (osd_wnd)
                ShowWindow(osd_wnd, SW_HIDE);
        }
        return 0;
    case WM_VK_ACTION:
        if (wp == HK_BRIGHT_DOWN || wp == HK_BRIGHT_UP)     /* plain F5 / F6, without Fn */
            brightness_key((int)wp);
        else
            volume_key((int)wp);
        return 0;
    case WM_VK_FKEY:
        type_fkey((int)wp);
        return 0;
    case WM_VK_RELOAD:
        mode_apply();
        return 0;
    case WM_VK_SEEN:
        if (seen_logged++ < 40)
            vk_log("keyboard: extended key, scan %02lX, VK %02lX",
                   ((unsigned long)lp >> 16) & 0xFF, (unsigned long)wp);
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_APMRESUMESUSPEND || wp == PBT_APMRESUMECRITICAL || wp == 0x12 /* RESUMEAUTOMATIC */) {
            vk_log("resumed");
            check();
        }
        return TRUE;
    case WM_ENDSESSION:
        if (wp)
            shutdown_keys();
        return 0;
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        shutdown_keys();
        vk_log("exit");
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(w, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev_inst, LPSTR cmdline, int show)
{
    WNDCLASSEXA wc;
    MSG msg;
    (void)prev_inst; (void)cmdline; (void)show;
    hinst = inst;
    CreateMutexA(0, TRUE, "FnKeys.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;
    log_init();
    vk_log("FnKeys build " VK_BUILD);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = main_proc;
    wc.hInstance = inst;
    wc.lpszClassName = "FnKeysMain";
    RegisterClassExA(&wc);
    wc.lpfnWndProc = osd_proc;
    wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    wc.lpszClassName = "FnKeysOsd";
    RegisterClassExA(&wc);
    main_wnd = CreateWindowExA(0, "FnKeysMain", "FnKeys", WS_OVERLAPPED, 0, 0, 0, 0, 0, 0, inst, 0);

    if (vxd_load()) {
        ec_enable(0);
        brightness_init();
        SetTimer(main_wnd, POLL_TIMER, POLL_MS, 0);
        SetTimer(main_wnd, CHECK_TIMER, CHECK_MS, 0);
    }
    mixer_init();
    hook_install();
    mode_apply();

    while (GetMessageA(&msg, 0, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (mx)
        mixerClose(mx);
    return 0;
}
