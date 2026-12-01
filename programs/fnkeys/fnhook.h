/* fnhook.h - messages FNHOOK.DLL posts to FNKEYS.EXE */
#ifndef FNHOOK_H
#define FNHOOK_H

#define WM_VK_ACTION    (WM_APP + 1)    /* wParam = HK_MUTE / HK_VOL_*, lParam = key lParam */
#define WM_VK_SEEN      (WM_APP + 2)    /* an unusual extended key: wParam = VK, lParam */
#define WM_VK_FKEY      (WM_APP + 3)    /* "without Fn" mode: Fn+F2..F4 pressed, wParam = HK_*:
                                           FNKEYS types the plain F key instead */
#define WM_VK_RELOAD    (WM_APP + 4)    /* to FNKEYS from Laptop Manager: the settings changed */

typedef LRESULT (CALLBACK *vk_keyproc_fn)(int, WPARAM, LPARAM);
typedef void (WINAPI *vk_set_fn)(HHOOK, HWND);
typedef void (WINAPI *vk_mode_fn)(int);         /* 1 = the keys work without Fn */
typedef void (WINAPI *vk_pass_fn)(int);         /* let the next n F2..F6 events through */

#endif
