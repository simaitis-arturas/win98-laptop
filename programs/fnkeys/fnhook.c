/* fnhook.c - FNHOOK.DLL: the system-wide keyboard hook behind FNKEYS.EXE.
 *
 * Windows 98 has no low-level keyboard hook, so a WH_KEYBOARD hook in a DLL
 * (loaded into every program that gets keyboard input) watches for the VAIO's
 * Fn volume keys - extended scan codes E0 20 / E0 2E / E0 30, see hklogic.c -
 * swallows them (so they never reach a program as D / C / B) and posts the
 * key-down to FNKEYS' window. Extended keys it does not know are posted too
 * (WM_VK_SEEN), so FNKEYS can log what the keyboard driver delivers.
 *
 * The hook handle and the window live in a shared section: every copy of the
 * DLL sees what FNKEYS set. No C runtime. */
#include <windows.h>
#include "hklogic.h"
#include "fnhook.h"

HHOOK vk_hook __attribute__((section(".shr"), shared)) = 0;
HWND vk_wnd __attribute__((section(".shr"), shared)) = 0;
/* "without Fn" mode: plain F2 ... F6 are the volume and brightness keys and
 * Fn + F2 ... F6 type the F keys. vk_pass counts the F key events FNKEYS
 * itself is typing (until vk_pass_until), which must reach the program. */
int vk_swap __attribute__((section(".shr"), shared)) = 0;
LONG vk_pass __attribute__((section(".shr"), shared)) = 0;
DWORD vk_pass_until __attribute__((section(".shr"), shared)) = 0;

/* extended keys every PC keyboard has: not worth a log line */
static int common_extended(unsigned scan)
{
    switch (scan) {
    case 0x1C: case 0x1D: case 0x35: case 0x37: case 0x38: case 0x46:
    case 0x47: case 0x48: case 0x49: case 0x4B: case 0x4D: case 0x4F:
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x5B: case 0x5C: case 0x5D:
        return 1;
    }
    return 0;
}

__declspec(dllexport) LRESULT CALLBACK vk_keyproc(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        unsigned long lp = (unsigned long)l;
        int a = hk_scan_action(lp);
        if (a) {                            /* Fn + F2 / F3 / F4 */
            if (!hk_key_up(lp) && vk_wnd)
                PostMessageA(vk_wnd, vk_swap ? WM_VK_FKEY : WM_VK_ACTION, (WPARAM)a, l);
            return 1;                       /* swallowed */
        }
        /* without Fn: a plain F2 ... F6 with no Alt, Ctrl or Shift (Alt+F4
           still closes a window, Ctrl+F4 a document, Shift+F3 ...) */
        if (vk_swap && (a = hk_plain_action(lp)) != 0 && !(lp & (1ul << 29)) &&
            GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0) {
            if (vk_pass > 0 && (LONG)(vk_pass_until - GetTickCount()) > 0)
                InterlockedDecrement(&vk_pass);     /* typed by FNKEYS: a real F key */
            else {
                if (!hk_key_up(lp) && vk_wnd)
                    PostMessageA(vk_wnd, WM_VK_ACTION, (WPARAM)a, l);
                return 1;
            }
        }
        if ((lp & (1ul << 24)) && !hk_key_up(lp) && vk_wnd &&
            !common_extended((unsigned)((lp >> 16) & 0xFF)))
            PostMessageA(vk_wnd, WM_VK_SEEN, w, l);
    }
    return CallNextHookEx(vk_hook, code, w, l);
}

__declspec(dllexport) void WINAPI vk_set(HHOOK h, HWND wnd)
{
    vk_hook = h;
    vk_wnd = wnd;
}

__declspec(dllexport) void WINAPI vk_mode(int without_fn)
{
    vk_swap = without_fn;
    vk_pass = 0;
}

__declspec(dllexport) void WINAPI vk_pass_keys(int n)
{
    vk_pass = n;
    vk_pass_until = GetTickCount() + 500;
}

BOOL WINAPI DllMainCRTStartup(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(inst);
    return TRUE;
}
