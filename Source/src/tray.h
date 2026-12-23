#pragma once
#include <windows.h>
#include <shellapi.h>
#include <string>
#include "autostart.h"

#define WM_APP_TRAY (WM_APP + 100)
#define ID_TRAY_SHOW 41001
#define ID_TRAY_AUTOSTART 41002
#define ID_TRAY_EXIT 41003
#define ID_TRAY_TOPMOST 41004
#define ID_TRAY_SETTINGS 41005
#define ID_TRAY_BRIGHTNESS 41006

namespace Tray {
inline NOTIFYICONDATAW g_nid{};
inline bool g_added = false;

inline void Add(HWND hwnd) {
    if (g_added) return;
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    HICON appIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                  0, 0, LR_DEFAULTSIZE | LR_SHARED));
    g_nid.hIcon = appIcon ? appIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"DeskPulse");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    g_added = true;
}
inline void Remove() {
    if (!g_added) return;
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    g_added = false;
}
inline void ShowMenu(HWND hwnd, bool visible, bool topmost) {
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (visible ? MF_CHECKED : 0), ID_TRAY_SHOW, visible ? L"Скрыть остров" : L"Показать остров");
    AppendMenuW(menu, MF_STRING | (topmost ? MF_CHECKED : 0), ID_TRAY_TOPMOST, L"Поверх всех окон");
    AppendMenuW(menu, MF_STRING | (Autostart::IsEnabled() ? MF_CHECKED : 0), ID_TRAY_AUTOSTART, L"Запускать с Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_SETTINGS, L"Настройки...");
    AppendMenuW(menu, MF_STRING, ID_TRAY_BRIGHTNESS, L"Яркость (цикл)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Выход");
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd, WM_NULL, 0, 0);
}
} // namespace Tray
