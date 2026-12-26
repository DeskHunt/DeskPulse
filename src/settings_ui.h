#pragma once
// DeskPulse — settings window.
// A self-drawn dark Direct2D window (no stock Win32 dialogs): appearance,
// accent-coloured outline, opacity 0..100, six backgrounds, and a reorderable
// tab list. Visual options are previewed live through an in-memory copy of the
// settings store; "Сохранить" writes it to disk, closing without saving puts
// the previous snapshot back.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <utility>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cwchar>
#include "wh_compat.h"
#include "autostart.h"
#include "DeskPulseVersion.h"
#include "scene_registry.h"
#include "watch_clock_style.h"
#include "updater.h"
#include "battery_core.h"

namespace Scenes = DeskPulse::Scenes;
namespace BatteryCore = DeskPulse::BatteryCore;

namespace SettingsUI {

using Microsoft::WRL::ComPtr;

// ── tiny setting helpers ─────────────────────────────────────────────────────
struct MonitorOption {
    std::wstring id;      // stable system monitor id (saved in Appearance.MonitorId)
    std::wstring label;   // "Монитор N — W×H"
    bool primary = false;
};
struct UiHooks {
    std::vector<MonitorOption> (*listMonitors)() = nullptr;  // cached, no enumeration
    void (*clearClipboard)() = nullptr;
    void (*timerPrimary)() = nullptr;
    void (*timerReset)() = nullptr;
    void (*timerSkip)() = nullptr;
    std::wstring (*timerPrimaryLabel)() = nullptr;
    std::wstring (*timerStatus)() = nullptr;
    std::wstring (*timerStats)() = nullptr;
    void (*updateCheck)() = nullptr;
    void (*updateDownload)() = nullptr;
    void (*updateCancelDownload)() = nullptr;
    void (*updateInstall)() = nullptr;
    void (*updateOpenRelease)() = nullptr;
};
// Posted (not sent) to the Settings window when an update check or download
// finishes on a background worker thread.
inline constexpr UINT kUpdaterChangedMessage = WM_APP + 0x460;
// Posted when the cached monitor list changes (hot-plug / topology change).
inline constexpr UINT kMonitorsChangedMessage = WM_APP + 0x463;
// Versioned settings-route IPC payload: {version, page}. Delivered with
// WM_COPYDATA dwData = kRouteCopyDataMagic to the tray owner window.
inline constexpr ULONG_PTR kRouteCopyDataMagic = 0x44505231;  // 'DPR1'
inline constexpr DWORD kRouteIpcVersion = 1;
struct RouteRequest { DWORD version; DWORD page; };
inline UiHooks g_hooks;

inline std::wstring GetStr(const wchar_t* k, const wchar_t* def = L"") {
    const std::wstring v = WhCompat::GetString(k);
    return v.empty() ? std::wstring(def) : v;
}
inline int GetInt(const wchar_t* k, int def) {
    const std::wstring v = WhCompat::GetString(k);
    return v.empty() ? def : _wtoi(v.c_str());
}
inline bool GetBool(const wchar_t* k, bool def) {
    const std::wstring v = WhCompat::GetString(k);
    if (v.empty()) return def;
    return !(_wcsicmp(v.c_str(), L"0") == 0 || _wcsicmp(v.c_str(), L"false") == 0);
}

// Writes to the in-memory store without touching disk. Returns true if changed.
inline bool SetTransient(const wchar_t* key, const std::wstring& value) {
    std::lock_guard<std::mutex> lock(WhCompat::Mutex());
    auto& store = WhCompat::Store();
    auto it = store.find(key);
    if (it != store.end() && it->second == value) return false;
    store[key] = value;
    return true;
}

inline std::vector<std::pair<std::wstring, std::wstring>> SnapshotStore() {
    std::lock_guard<std::mutex> lock(WhCompat::Mutex());
    const auto& store = WhCompat::Store();
    return std::vector<std::pair<std::wstring, std::wstring>>(store.begin(), store.end());
}
inline void RestoreStore(const std::vector<std::pair<std::wstring, std::wstring>>& snap) {
    std::lock_guard<std::mutex> lock(WhCompat::Mutex());
    auto& store = WhCompat::Store();
    std::wstring lastScene;
    const auto sceneIt = store.find(L"Scene.Last");
    if (sceneIt != store.end()) lastScene = sceneIt->second;
    store.clear();
    for (const auto& kv : snap) store[kv.first] = kv.second;
    // Last selected scene is app state, not an appearance change previewed by
    // this window; Discard must not roll it back.
    if (!lastScene.empty()) store[L"Scene.Last"] = lastScene;
}

// Single DeskPulse process hosts every selected monitor's overlay window. Live
// previews are forwarded to overlay windows with WM_COPYDATA (the primary-role
// overlay reloads the shared settings and wakes the others); Save/Cancel
// broadcasts a reload so every overlay and the Settings window stay in sync.
inline constexpr ULONG_PTR kSettingCopyDataMagic = 0x44505350;  // 'DPSP'
inline constexpr UINT kReloadSettingsMessage = WM_APP + 0x451;

inline BOOL CALLBACK BroadcastSettingProc(HWND h, LPARAM lp) {
    wchar_t cls[64] = {};
    if (!GetClassNameW(h, cls, 64)) return TRUE;
    // Overlays preview the change live; an open Settings window also follows
    // theme / accent changes so both windows always look the same.
    if (wcscmp(cls, L"DeskPulse.Overlay") != 0 && wcscmp(cls, L"DeskPulse.Settings") != 0) return TRUE;
    DWORD_PTR res = 0;
    SendMessageTimeoutW(h, WM_COPYDATA, 0, lp, SMTO_ABORTIFHUNG | SMTO_BLOCK, 150, &res);
    return TRUE;
}
inline void BroadcastSetting(const wchar_t* key, const wchar_t* value) {
    std::wstring payload(key);
    payload.push_back(L'\0');
    payload += value ? value : L"";
    payload.push_back(L'\0');
    COPYDATASTRUCT cds{};
    cds.dwData = kSettingCopyDataMagic;
    cds.cbData = static_cast<DWORD>(payload.size() * sizeof(wchar_t));
    cds.lpData = payload.data();
    EnumWindows(BroadcastSettingProc, reinterpret_cast<LPARAM>(&cds));
}

inline BOOL CALLBACK BroadcastReloadProc(HWND h, LPARAM) {
    wchar_t cls[64] = {};
    if (GetClassNameW(h, cls, 64) && wcscmp(cls, L"DeskPulse.Overlay") == 0) {
        PostMessageW(h, kReloadSettingsMessage, 0, 0);
    }
    return TRUE;
}
inline void BroadcastReloadToOverlays() { EnumWindows(BroadcastReloadProc, 0); }

// ── system volume (COM-safe init/uninit) ─────────────────────────────────────
inline int GetSystemVolumePercent() {
    int pct = -1;
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitCom = (comHr == S_OK || comHr == S_FALSE);
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) && en) {
        IMMDevice* dev = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
            IAudioEndpointVolume* vol = nullptr;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&vol)) && vol) {
                float scalar = 0.f;
                if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&scalar))) pct = (int)(scalar * 100.f + 0.5f);
                vol->Release();
            }
            dev->Release();
        }
        en->Release();
    }
    if (uninitCom) CoUninitialize();
    return pct;
}

inline void SetSystemVolumePercent(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitCom = (comHr == S_OK || comHr == S_FALSE);
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) && en) {
        IMMDevice* dev = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev) {
            IAudioEndpointVolume* vol = nullptr;
            if (SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&vol)) && vol) {
                vol->SetMasterVolumeLevelScalar(pct / 100.f, nullptr);
                vol->Release();
            }
            dev->Release();
        }
        en->Release();
    }
    if (uninitCom) CoUninitialize();
}

// ── options ──────────────────────────────────────────────────────────────────
struct NamedOption { const wchar_t* id; const wchar_t* label; };

inline const NamedOption kBackdrops[] = {
    {L"blur", L"Размытие (Blur)"},
    {L"acrylic", L"Акрил (Acrylic)"},
    {L"matte", L"Матовый"},
    {L"gradient", L"Градиент"},
    {L"aurora", L"Аврора"},
    {L"none", L"Без фона"},
};
constexpr int kBackdropCount = 6;

inline const NamedOption kBaseThemes[] = {
    {L"dark", L"Тёмная"},
    {L"light", L"Светлая"},
};
constexpr int kThemeCount = 2;

struct AccentOption { const wchar_t* id; const wchar_t* label; uint32_t rgb; };
inline const AccentOption kAccents[] = {
    {L"cyan", L"Голубой", 0x5CC8FF},
    {L"blue", L"Синий", 0x4D8DFF},
    {L"indigo", L"Индиго", 0x6C7BFF},
    {L"purple", L"Фиолетовый", 0xB06CFF},
    {L"magenta", L"Пурпурный", 0xE05CFF},
    {L"pink", L"Розовый", 0xFF6FB5},
    {L"red", L"Красный", 0xFF4D5E},
    {L"coral", L"Коралловый", 0xFF7A5C},
    {L"orange", L"Оранжевый", 0xFF9A3D},
    {L"amber", L"Янтарный", 0xFFC857},
    {L"yellow", L"Жёлтый", 0xFFE45C},
    {L"lime", L"Лаймовый", 0xB6E85A},
    {L"green", L"Зелёный", 0x57D38C},
    {L"teal", L"Бирюзовый", 0x2ED3B7},
    {L"silver", L"Серебристый", 0xC7D2E5},
};
constexpr int kAccentCount = 15;

// Shape styles shared with the island's right-click menu and LoadSettings via
// the single Appearance.ShapeStyle config key.
struct ShapeOption { const wchar_t* id; const wchar_t* line1; const wchar_t* line2; bool topOnly; };
inline const ShapeOption kShapes[] = {
    {L"pill", L"Остров", L"iPhone", false},
    {L"w11", L"Панель", L"Windows 11", false},
    {L"notch", L"Вырез", L"macOS", true},
    {L"winnotch", L"Вырез", L"Windows", true},
};
constexpr int kShapeCount = 4;
// User-visible option names for the General tab "Стиль острова" dropdown.
// The same four values are persisted in Appearance.ShapeStyle (independent of
// the colour theme) and remain available from the island's context menu.
inline const NamedOption kShapeOptions[] = {
    {L"pill",     L"Остров macOS"},
    {L"w11",      L"Остров Windows"},
    {L"notch",    L"Вырез macOS"},
    {L"winnotch", L"Вырез Windows"},
};

// Island mode and position options shared by the Settings dropdowns and the
// island's existing persisted keys (Appearance.StripMode / Appearance.Position).
inline const NamedOption kIslandModes[] = {
    {L"0", L"Остров"},
    {L"1", L"Полоска"},
};
constexpr int kIslandModeCount = 2;
inline const NamedOption kIslandPositions[] = {
    {L"top-center", L"Сверху по центру"},
    {L"top-left", L"Сверху слева"},
    {L"top-right", L"Сверху справа"},
    {L"bottom-center", L"Снизу по центру"},
    {L"bottom-left", L"Снизу слева"},
    {L"bottom-right", L"Снизу справа"},
};
constexpr int kIslandPositionCount = 6;
// Global monitor mode (Appearance.MonitorMode). "all" is the default for
// existing users; "single" shows the island only on Appearance.MonitorId.
inline const NamedOption kMonitorModes[] = {
    {L"all", L"Всех мониторах"},
    {L"single", L"Одном мониторе"},
};
constexpr int kMonitorModeCount = 2;

// A lightweight view of the unified scene registry (scene_registry.h). The
// registry is the single source of truth for ids, titles, toggle keys, page
// routing and default order.
struct TabRowDef { const wchar_t* kind; const wchar_t* label; const wchar_t* toggleKey; };
inline const TabRowDef* TabRowsData() {
    static const TabRowDef rows[Scenes::kSceneCount] = {
        {Scenes::Def(Scenes::Id::Watch).stableId, Scenes::Def(Scenes::Id::Watch).title, Scenes::Def(Scenes::Id::Watch).toggleKey},
        {Scenes::Def(Scenes::Id::Volume).stableId, Scenes::Def(Scenes::Id::Volume).title, Scenes::Def(Scenes::Id::Volume).toggleKey},
        {Scenes::Def(Scenes::Id::SystemMonitor).stableId, Scenes::Def(Scenes::Id::SystemMonitor).title, Scenes::Def(Scenes::Id::SystemMonitor).toggleKey},
        {Scenes::Def(Scenes::Id::Bluetooth).stableId, Scenes::Def(Scenes::Id::Bluetooth).title, Scenes::Def(Scenes::Id::Bluetooth).toggleKey},
        {Scenes::Def(Scenes::Id::Calendar).stableId, Scenes::Def(Scenes::Id::Calendar).title, Scenes::Def(Scenes::Id::Calendar).toggleKey},
        {Scenes::Def(Scenes::Id::Weather).stableId, Scenes::Def(Scenes::Id::Weather).title, Scenes::Def(Scenes::Id::Weather).toggleKey},
        {Scenes::Def(Scenes::Id::DeskTimer).stableId, Scenes::Def(Scenes::Id::DeskTimer).title, Scenes::Def(Scenes::Id::DeskTimer).toggleKey},
        {Scenes::Def(Scenes::Id::Files).stableId, Scenes::Def(Scenes::Id::Files).title, Scenes::Def(Scenes::Id::Files).toggleKey},
        {Scenes::Def(Scenes::Id::Clipboard).stableId, Scenes::Def(Scenes::Id::Clipboard).title, Scenes::Def(Scenes::Id::Clipboard).toggleKey},
    };
    return rows;
}
constexpr int kRowCount = Scenes::kSceneCount;

inline const TabRowDef* FindRowDef(const std::wstring& kind) {
    const TabRowDef* rows = TabRowsData();
    for (int i = 0; i < kRowCount; ++i) {
        if (kind == rows[i].kind) return &rows[i];
    }
    return nullptr;
}
inline bool IsVisibleKind(const std::wstring& kind) { return FindRowDef(kind) != nullptr; }

inline std::wstring ActiveCalendarWeatherModeStr() {
    return GetStr(L"Modules.CalendarWeatherMode", L"both");
}

inline bool IsCalendarWeatherKind(const std::wstring& kind) {
    return kind == L"calendar" || kind == L"weather";
}

inline bool SceneKindShownInMode(const std::wstring& kind) {
    if (kind == L"calendar") return Scenes::ModeShowsCalendar(ActiveCalendarWeatherModeStr());
    if (kind == L"weather") return Scenes::ModeShowsWeather(ActiveCalendarWeatherModeStr());
    return true;
}

inline std::wstring CanonicalSceneToken(std::wstring token) {
    const int idx = Scenes::CanonicalIndexFromToken(std::move(token));
    return idx < 0 ? std::wstring() : std::wstring(Scenes::DefAt(idx).stableId);
}

// All registered scenes in the saved order (Calendar and Weather are always
// adjacent, Calendar first), including disabled/hidden scenes so their slots
// are remembered while they are not listed.
inline std::vector<std::wstring> FullTabOrderFromStore() {
    std::vector<std::wstring> out;
    for (Scenes::Id id : Scenes::ParseOrder(GetStr(L"Modules.TabOrder", L""))) {
        out.emplace_back(Scenes::Def(id).stableId);
    }
    return out;
}

// Keeps the Calendar -> Weather pair adjacent in a string scene order, at the
// position of the first Calendar/Weather token.
inline void NormalizeSceneOrderPair(std::vector<std::wstring>& order) {
    std::vector<std::wstring> out;
    out.reserve(order.size() + 2);
    bool inserted = false;
    for (const std::wstring& kind : order) {
        if (IsCalendarWeatherKind(kind)) {
            if (!inserted) {
                out.emplace_back(L"calendar");
                out.emplace_back(L"weather");
                inserted = true;
            }
            continue;
        }
        out.push_back(kind);
    }
    if (!inserted) {
        out.emplace_back(L"calendar");
        out.emplace_back(L"weather");
    }
    order.swap(out);
}

// ── colours ──────────────────────────────────────────────────────────────────
inline D2D1_COLOR_F C(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
}
inline COLORREF ToColorRef(uint32_t rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}
// The Settings window follows the same BaseTheme + AccentName pair as the
// island. Palette entries are mutable so switching theme at runtime recolours
// every card, field, text and the native title bar immediately.
inline uint32_t kColBg = 0x0F1015;
inline uint32_t kColCard = 0x181A21;
inline uint32_t kColCardBorder = 0x272B35;
inline uint32_t kColField = 0x20232C;
inline uint32_t kColFieldBorder = 0x333846;
inline uint32_t kColText = 0xF3F5FA;
inline uint32_t kColMuted = 0x99A1B3;
inline uint32_t kColSubtle = 0x6E7688;
inline uint32_t kColDanger = 0xFF6B6B;
inline uint32_t kColFieldHover = 0x282C37;
inline uint32_t kColPopup = 0x1C1F27;
inline uint32_t kColPos = 0x57D38C;
inline uint32_t kColNeg = 0xFF6B6B;
inline bool g_lightTheme = false;

inline int g_themeIndex = 0;
inline void UpdatePalette() {
    g_lightTheme = (g_themeIndex == 1);
    if (g_lightTheme) {
        kColBg = 0xEEF2F9;
        kColCard = 0xFFFFFF;
        kColCardBorder = 0xD5DCE9;
        kColField = 0xF4F6FB;
        kColFieldBorder = 0xC7D0E0;
        kColText = 0x161B26;
        kColMuted = 0x586274;
        kColSubtle = 0x7B8598;
        kColDanger = 0xE5484D;
        kColFieldHover = 0xE7ECF5;
        kColPopup = 0xFFFFFF;
        kColPos = 0x1F9D63;
        kColNeg = 0xE5484D;
    } else {
        kColBg = 0x0F1015;
        kColCard = 0x181A21;
        kColCardBorder = 0x272B35;
        kColField = 0x20232C;
        kColFieldBorder = 0x333846;
        kColText = 0xF3F5FA;
        kColMuted = 0x99A1B3;
        kColSubtle = 0x6E7688;
        kColDanger = 0xFF6B6B;
        kColFieldHover = 0x282C37;
        kColPopup = 0x1C1F27;
        kColPos = 0x57D38C;
        kColNeg = 0xFF6B6B;
    }
}

inline int g_accentIndex = 0;
inline D2D1_COLOR_F AccentColor() { return C(kAccents[g_accentIndex].rgb); }
// Text/ticks drawn on top of an accent-filled surface stay dark in both themes.
inline D2D1_COLOR_F AccentInk() { return C(0x10141C); }

// ── state ────────────────────────────────────────────────────────────────────
inline HWND g_wnd = nullptr;
inline HWND g_edit = nullptr;
inline void (*g_applyFn)() = nullptr;
inline HFONT g_editFont = nullptr;
inline HBRUSH g_editBrush = nullptr;
inline bool g_loading = true;
inline bool g_dirty = false;
inline bool HasUnsavedPreview() { return g_wnd && IsWindow(g_wnd) && g_dirty; }
inline ULONGLONG g_savedFlashUntil = 0;
inline std::vector<std::pair<std::wstring, std::wstring>> g_snapshot;

inline int g_backdropIndex = 0;
inline int g_opacity = 100;
inline int g_volume = 50;
inline bool g_topmost = true;
inline bool g_autostart = false;
inline bool g_media = true;
inline bool g_calTime = true;
inline int g_shapeIndex = 0;
inline D2D1_RECT_F g_shapeCards[kShapeCount];
inline std::wstring g_city;

struct RowUi {
    std::wstring kind;
    bool checked = true;
    D2D1_RECT_F row{};
    D2D1_RECT_F cb{};
    D2D1_RECT_F up{};
    D2D1_RECT_F down{};
};
inline RowUi g_rows[kRowCount];
inline int g_visibleRowCount = 0;
inline std::vector<std::wstring> g_sceneOrder;

// Open dropdown lists: the Main-page selectors share one engine with the
// generic Choice rows of every other settings page.
enum class DropKind { None, Backdrop, Theme, IslandMode, IslandPosition, MonitorMode, MonitorChoice, IslandShape, GenericChoice };
inline DropKind g_dropOpen = DropKind::None;
inline std::vector<MonitorOption> g_monitorOptions;  // refreshed from cached monitor list
constexpr float kRowsTopDip = 194.0f;
constexpr float kRowHDip = 36.0f;  // up to 9 scene rows (Calendar + Weather in combined mode) fit above the reset button
constexpr float kContentTopDip = 76.0f;
constexpr float kFooterReserveDip = 68.0f;
constexpr float kMainContentBottomDip = 972.0f;
inline int g_clientH = 0;
inline int g_clientW = 0;
inline float g_scrollY = 0.0f;
inline float g_scrollMax = 0.0f;
constexpr float kSwatchRow0Y = 208.0f;
constexpr float kSwatchRow1Y = 230.0f;
constexpr float kSwatchCol0X = 340.0f;
constexpr float kSwatchStepX = 23.0f;
constexpr float kSwatchRow1Offset = 11.5f;
constexpr int kSwatchPerRow = 8;
inline float SwatchCenterX(int i) {
    return kSwatchCol0X + (i % kSwatchPerRow) * kSwatchStepX + (i >= kSwatchPerRow ? kSwatchRow1Offset : 0.0f);
}

// ── extra settings pages (Modules / Monitor / Bluetooth / Clipboard / Timer) ─
// They share one generic list renderer: every page is a vertical list of
// toggles, choices, numbers, buttons, edit fields and info notes.
enum class PageRowType { Toggle, Choice, Number, Button, Info, Edit, BatteryAlerts };
enum class PageAction { None, Toggle, Cycle, Number, ClearClipboard, TimerPrimary, TimerReset, TimerSkip, SelectAllDisks, SelectNoDisks, UpdateCheck, UpdateDownload, UpdateCancelDownload, UpdateInstall, UpdateOpenRelease };

inline HWND g_edit2 = nullptr;               // native edit for generic Edit rows (weather city / excluded apps)
inline bool g_genericEditActive = false;
inline D2D1_RECT_F g_genericEditRect{};
inline std::wstring g_genericEditKey;
inline std::wstring g_edit2LoadedKey;
inline int g_page = 0;
enum SettingsPage {
    PageMain = 0,
    PageScenes,
    PageWatch,
    PageVolume,
    PageSystemMonitor,
    PageBluetooth,
    PageCalendarWeather,
    PageDeskTimer,
    PageFiles,
    PageClipboard,
    PageUpdates,
    PageCount
};
constexpr int kPageCount = PageCount;
static_assert(kPageCount == static_cast<int>(Scenes::SettingsPage::Count), "settings pages must match the scene registry");
inline D2D1_RECT_F g_pageTabs[kPageCount];

struct PageRow {
    PageRowType type = PageRowType::Info;
    PageAction action = PageAction::None;
    std::wstring key;
    std::wstring label;
    std::wstring value;
    bool checked = false;
    int number = 0;
    int choiceIndex = 0;  // currently selected index for PageRowType::Choice (safe fallback = default option)
    int minV = 0, maxV = 100, step = 1;
    bool danger = false;
    bool compact = false;   // shorter row (disk checkboxes / bulk buttons)
    std::vector<std::wstring> options;
    std::vector<std::wstring> optionLabels;
    D2D1_RECT_F rect{};
    D2D1_RECT_F choiceRect{};
    D2D1_RECT_F minusRect{};
    D2D1_RECT_F plusRect{};
    D2D1_RECT_F cbRect{};
    D2D1_RECT_F editRect{};
    bool expanded = false;         // BatteryAlerts: hovered/pinned open
    D2D1_RECT_F lowToggleRect{}, lowMinusRect{}, lowPlusRect{};
    D2D1_RECT_F critToggleRect{}, critMinusRect{}, critPlusRect{};
    D2D1_RECT_F connectToggleRect{}, disconnectToggleRect{};
};
inline std::vector<PageRow> g_pageRows;
inline PageRow g_dropChoiceRow;  // snapshot of the generic Choice row whose dropdown is open
// Hover-expandable "Уведомления о батарее" block on the System Monitor page.
// The header click pins it open, so the settings do not depend on hover alone.
inline bool g_batteryAlertsPinned = false;
inline bool g_batteryAlertsHoverOpen = false;
inline bool g_batteryAlertsMouseTracked = false;
inline D2D1_RECT_F g_batteryAlertsHeaderRect{};
inline D2D1_RECT_F g_batteryAlertsRegionRect{};
inline constexpr float kBatteryAlertsHeaderH = 34.0f;
inline constexpr float kBatteryAlertsBodyH = 98.0f;
inline constexpr float kBatteryAlertsExpandedH = kBatteryAlertsHeaderH + kBatteryAlertsBodyH;

inline int GenericRowId(int row, int sub = 0) { return 500 + row * 10 + sub; }
inline int PageTabId(int page) { return 400 + page; }

inline float g_scale = 1.0f;
inline int g_hot = 0;
inline int g_activeSlider = 0;
inline int g_dragRow = -1;
inline bool g_dragMoved = false;
inline POINT g_dragStart{};
inline POINT g_mouse{-1, -1};

// layout rects, in physical pixels
inline D2D1_RECT_F g_rcCardAppearance{}, g_rcCardStyle{}, g_rcCardSystem{}, g_rcCardInfo{};
inline D2D1_RECT_F g_rcCardTabs{}, g_rcCardIsland{};
inline D2D1_RECT_F g_rcBackdrop{}, g_rcTheme{}, g_rcIslandShape{}, g_rcIslandMode{}, g_rcIslandPosition{};
inline D2D1_RECT_F g_rcMonitorMode{}, g_rcMonitorChoice{};
inline bool g_rcMonitorChoiceVisible = false;
inline bool g_monitorFallbackActive = false;
inline std::wstring g_monitorFallbackLabel;
inline D2D1_RECT_F g_rcOffsetXMinus{}, g_rcOffsetXPlus{}, g_rcOffsetYMinus{}, g_rcOffsetYPlus{};
inline D2D1_RECT_F g_swatches[kAccentCount];
inline D2D1_RECT_F g_rcOpacity{}, g_rcVolume{}, g_rcCityLabel{}, g_rcCity{};
inline D2D1_RECT_F g_rcTopmost{}, g_rcAutostart{}, g_rcMedia{}, g_rcCalTime{}, g_rcReset{};
inline D2D1_RECT_F g_rcSave{}, g_rcClose{};

inline float P(float dip) { return dip * g_scale; }
inline D2D1_RECT_F Rc(float l, float t, float r, float b) {
    return D2D1::RectF(l * g_scale, t * g_scale, r * g_scale, b * g_scale);
}
inline bool InRect(const D2D1_RECT_F& r, int x, int y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

// hit ids
enum : int {
    ID_NONE = 0,
    ID_BACKDROP_FIELD, ID_THEME_FIELD, ID_ISLAND_SHAPE_FIELD,
    ID_SAVE, ID_CLOSE, ID_TOPMOST, ID_AUTOSTART, ID_MEDIA, ID_CALTIME, ID_RESET,
    ID_SWATCH_BASE = 200,
    ID_SHAPE_BASE = 250,
    ID_OPACITY = 40, ID_VOLUME = 41,
    ID_ISLAND_MODE_FIELD, ID_ISLAND_POS_FIELD,
    ID_MONITOR_MODE_FIELD, ID_MONITOR_CHOICE_FIELD,
    ID_OFFSET_X_MINUS, ID_OFFSET_X_PLUS, ID_OFFSET_Y_MINUS, ID_OFFSET_Y_PLUS,
    ID_DROPDOWN_ITEM_BASE = 60,
    ID_ROW_BASE = 100,  // + row*10 + (0 row, 1 checkbox, 2 up, 3 down)
};
inline int RowId(int row, int sub) { return ID_ROW_BASE + row * 10 + sub; }

inline void ApplyLive() {
    g_dirty = true;
    if (g_applyFn) g_applyFn();
}
inline void ApplyThrottled() {
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - last >= 35 || now < last) {
        last = now;
        g_dirty = true;
        if (g_applyFn) g_applyFn();
    }
}

// Stores a value in memory, forwards it to every overlay instance, and returns
// true when it actually changed.
inline bool SetAndBroadcast(const wchar_t* key, const std::wstring& value) {
    if (!SetTransient(key, value)) return false;
    BroadcastSetting(key, value.c_str());
    return true;
}
inline void PushSetting(const wchar_t* key, const std::wstring& value) {
    if (SetAndBroadcast(key, value)) ApplyLive();
}

// ── generic settings pages ──────────────────────────────────────────────────
inline void CollectFixedDrives(std::vector<std::wstring>& ids, std::vector<std::wstring>& labels) {
    ids.clear(); labels.clear();
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        const wchar_t upper = static_cast<wchar_t>(L'A' + i);
        wchar_t root[4] = {upper, L':', L'\\', 0};
        const UINT type = GetDriveTypeW(root);
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        ULARGE_INTEGER avail = {}, total = {}, totalFree = {};
        if (!GetDiskFreeSpaceExW(root, &avail, &total, &totalFree) || total.QuadPart == 0) continue;
        ids.push_back(std::wstring(1, static_cast<wchar_t>(L'a' + i)));
        labels.push_back(std::wstring(L"Диск ") + upper + L":");
    }
}

inline bool DiskSelectionIsAll(const std::wstring& sel) {
    return sel.empty() || _wcsicmp(sel.c_str(), L"all") == 0 || _wcsicmp(sel.c_str(), L"system") == 0;
}

inline bool DiskSelectionHas(const std::wstring& sel, wchar_t lowerLetter) {
    if (DiskSelectionIsAll(sel)) return true;
    if (_wcsicmp(sel.c_str(), L"none") == 0) return false;
    for (wchar_t c : sel) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
        if (c == lowerLetter) return true;
    }
    return false;
}

// Bridges the right-click StripModeOverride mechanism and the Settings switch
// without changing the existing persisted keys: the visible state is the
// effective strip mode, and selecting it in Settings clears any local override.
inline int EffectiveStripMode() {
    const int setting = GetInt(L"Appearance.StripMode", 0) != 0 ? 1 : 0;
    int overrideVal = GetInt(L"StripModeOverride", -1);
    if (overrideVal >= 0 && GetInt(L"StripModeOverrideBase", -1) != setting) overrideVal = -1;
    return overrideVal >= 0 ? (overrideVal != 0 ? 1 : 0) : setting;
}

inline void BuildPageRows() {
    g_pageRows.clear();
    g_genericEditActive = false;
    g_genericEditKey.clear();
    g_batteryAlertsHeaderRect = {};
    g_batteryAlertsRegionRect = {};
    if (g_page <= 0) return;

    auto toggle = [&](const wchar_t* key, const wchar_t* label, bool def = true) {
        PageRow r; r.type = PageRowType::Toggle; r.action = PageAction::Toggle;
        r.key = key; r.label = label; r.checked = GetBool(key, def);
        g_pageRows.push_back(std::move(r));
    };
    auto number = [&](const wchar_t* key, const wchar_t* label, int lo, int hi, int step, int def) {
        PageRow r; r.type = PageRowType::Number; r.action = PageAction::Number;
        r.key = key; r.label = label; r.minV = lo; r.maxV = hi; r.step = step;
        r.number = std::clamp(GetInt(key, def), lo, hi);
        r.value = std::to_wstring(r.number);
        g_pageRows.push_back(std::move(r));
    };
    auto choice = [&](const wchar_t* key, const wchar_t* label,
                      std::vector<std::wstring> ids, std::vector<std::wstring> labels, const wchar_t* def) {
        PageRow r; r.type = PageRowType::Choice; r.action = PageAction::Cycle;
        r.key = key; r.label = label; r.options = std::move(ids); r.optionLabels = std::move(labels);
        const std::wstring cur = GetStr(key, def);
        int selected = -1;
        for (size_t i = 0; i < r.options.size(); ++i) {
            if (_wcsicmp(r.options[i].c_str(), cur.c_str()) == 0) { selected = static_cast<int>(i); break; }
        }
        if (selected < 0) {
            for (size_t i = 0; i < r.options.size(); ++i) {
                if (_wcsicmp(r.options[i].c_str(), def) == 0) { selected = static_cast<int>(i); break; }
            }
        }
        if (selected < 0) selected = 0;
        r.choiceIndex = selected;
        r.value = selected >= 0 && selected < static_cast<int>(r.optionLabels.size()) ? r.optionLabels[static_cast<size_t>(selected)] : cur;
        g_pageRows.push_back(std::move(r));
    };
    auto button = [&](PageAction action, const wchar_t* label, bool danger = false) {
        PageRow r; r.type = PageRowType::Button; r.action = action; r.label = label; r.value = label; r.danger = danger;
        g_pageRows.push_back(std::move(r));
    };
    auto info = [&](const std::wstring& text) {
        PageRow r; r.type = PageRowType::Info; r.label = text;
        g_pageRows.push_back(std::move(r));
    };
    auto edit = [&](const wchar_t* key, const wchar_t* label) {
        PageRow r; r.type = PageRowType::Edit; r.key = key; r.label = label; r.value = GetStr(key, L"");
        g_pageRows.push_back(std::move(r));
    };

    switch (g_page) {
        case PageScenes:
            {
                const std::wstring mode = ActiveCalendarWeatherModeStr();
                for (const Scenes::SceneDef& def : Scenes::kScenes) {
                    // Calendar and Weather are separate registered scenes; the
                    // mode only hides the inactive one. Both share the master
                    // Calendar / Weather scene toggle.
                    if (Scenes::IsCalendarWeather(def.id) && !Scenes::ModeShowsScene(def.id, mode)) continue;
                    if (def.id == Scenes::Id::Watch) {
                        toggle(def.toggleKey, L"Watch (закреплена первой)", def.defaultEnabled);
                    } else {
                        toggle(def.toggleKey, def.title, def.defaultEnabled);
                    }
                }
            }
            info(L"Watch — закреплённая первая сцена: её можно отключить, но нельзя переместить ниже. Отключённая сцена скрывается из списка «Сцены и порядок», не участвует в переключении и не запускается в интерфейсе; её настройки и данные сохраняются.");
            info(L"Media Control — динамическая сцена: при активной медиасессии появляется автоматически сразу после Watch (или первой, если Watch отключена) и исчезает вместе с сессией. В ручную сортировку она не входит и порядок остальных сцен не меняет.");
            toggle(L"Modules.Media", L"Media Control (системная функция)");
            break;
        case PageWatch:
            info(L"Watch — закреплённая первая сцена, когда включена; её можно отключить на вкладке «Сцены».\nПри появлении медиаплеера Media Control вставляется сразу после Watch, не заменяя её.");
            {
                // Global analog Watch dial style. Options come from the
                // extensible WatchClock profile registry (collections +
                // profiles); the persisted value is the profile ID. Unknown
                // stored IDs display and use the safe default profile.
                std::vector<std::wstring> ids, labels;
                for (size_t i = 0; i < DeskPulse::WatchClock::kProfileCount; ++i) {
                    ids.emplace_back(DeskPulse::WatchClock::kProfiles[i].id);
                    labels.emplace_back(DeskPulse::WatchClock::kProfiles[i].label);
                }
                choice(L"Modules.ClockStyle", L"Стиль часов", std::move(ids), std::move(labels),
                       DeskPulse::WatchClock::DefaultId());
            }
            toggle(L"Modules.ShowSeconds", L"Показывать секунды", false);
            choice(L"Modules.ClockFormat", L"Формат времени",
                   {L"system", L"24h", L"12h"},
                   {L"Как в Windows", L"24 часа", L"12 часов"}, L"system");
            toggle(L"Modules.DateFirst", L"Показывать дату перед временем", false);
            toggle(L"Modules.MediaPillClock", L"Показывать время в свёрнутой медиа-пилюле", false);
            info(L"Стиль часов меняет только аналоговый циферблат Watch. «С погодой» использует общий погодный сервис и кеш и не включает и не выключает сцену «Календарь / Погода».");
            break;
        case PageVolume:
            info(L"Громкость меняется кликом по шкале или перетаскиванием ползунка. Во время перетаскивания сцена остаётся на месте и не переключается.");
            info(L"Клавиши клавиатуры, мультимедийные клавиши и системные средства Windows продолжают менять громкость; шкала сразу показывает актуальное значение.");
            info(L"Кнопка с динамиком включает и выключает звук, кнопка смены устройства переключает устройство вывода.");
            break;
        case PageSystemMonitor: {
            toggle(L"Modules.HardwareShowCpu", L"Показывать CPU");
            toggle(L"Modules.HardwareShowRam", L"Показывать RAM");
            toggle(L"Modules.HardwareShowGpu", L"Показывать GPU");
            toggle(L"Modules.HardwareShowDisk", L"Показывать диски");
            toggle(L"Modules.HardwareShowNetUp", L"Показывать сеть: отдача (Net Up)");
            toggle(L"Modules.HardwareShowNetDown", L"Показывать сеть: загрузка (Net Down)");
            toggle(L"Modules.HardwareShowBattery", L"Показывать заряд батареи");
            {
                PageRow r;
                r.type = PageRowType::BatteryAlerts;
                r.label = L"Уведомления о батарее";
                r.expanded = g_batteryAlertsPinned || g_batteryAlertsHoverOpen;
                g_pageRows.push_back(std::move(r));
            }
            choice(L"Modules.HardwareNetUnits", L"Единицы сети",
                   {L"kbs", L"mbs"}, {L"КБ/с", L"МБ/с"}, L"kbs");
            number(L"Modules.HardwareRefreshMs", L"Частота обновления, мс", 250, 5000, 250, 1000);
            {
                std::vector<std::wstring> ids, labels;
                CollectFixedDrives(ids, labels);
                const std::wstring sel = GetStr(L"Modules.HardwareDiskDrive", L"all");
                if (ids.empty()) {
                    info(L"Логические диски не найдены. Подключите диск и откройте настройки снова.");
                } else {
                    for (size_t i = 0; i < ids.size(); ++i) {
                        PageRow r; r.type = PageRowType::Toggle; r.action = PageAction::Toggle;
                        r.key = L"Modules.HardwareDiskDrive@" + ids[i];
                        r.label = labels[i];
                        r.checked = DiskSelectionHas(sel, ids[i].empty() ? L'c' : ids[i][0]);
                        r.compact = true;
                        g_pageRows.push_back(std::move(r));
                    }
                }
                PageRow all; all.type = PageRowType::Button; all.action = PageAction::SelectAllDisks;
                all.label = L"Выбрать все диски"; all.value = all.label; all.compact = true;
                g_pageRows.push_back(std::move(all));
                PageRow none; none.type = PageRowType::Button; none.action = PageAction::SelectNoDisks;
                none.label = L"Снять все диски"; none.value = none.label; none.compact = true;
                g_pageRows.push_back(std::move(none));
            }
            break;
        }
        case PageBluetooth:
            toggle(L"Modules.BluetoothIndicator", L"Показывать индикатор Bluetooth в компактной панели");
            toggle(L"Modules.BluetoothLowBattery", L"Уведомления о заряде беспроводных устройств");
            number(L"Modules.BtThresholdWarn", L"Порог первого предупреждения, %", 1, 100, 1, 30);
            number(L"Modules.BtThresholdLow", L"Низкий заряд, %", 1, 100, 1, 15);
            number(L"Modules.BtThresholdCritical", L"Критический заряд, %", 1, 100, 1, 5);
            toggle(L"Modules.BluetoothShowBattery", L"Показывать заряд устройств в сцене Bluetooth");
            info(L"Первый порог — обычное предупреждение, низкий заряд — усиленное, критический — остаётся на экране до подтверждённой зарядки устройства.\nУведомления первого уровня и низкого заряда закрываются после наведения курсора на остров и ухода с него.");
            info(L"Порог срабатывает, когда заряд становится не выше значения, один раз за цикл разряда. Если значения конфликтуют, они упорядочиваются: первый порог ≥ низкий ≥ критический.\nЗарядка определяется системным признаком, а если Windows его не предоставляет — двумя последовательными повышениями заряда.");
            info(L"Устройства, не сообщающие заряд, показываются как «Неизвестно».");
            break;
        case PageCalendarWeather:
            choice(L"Modules.CalendarWeatherMode", L"Режим сцены",
                   {L"calendar", L"weather", L"both"},
                   {L"Только календарь", L"Только погода", L"Календарь + погода"}, L"both");
            edit(L"Modules.WeatherCity", L"Город для погоды");
            toggle(L"Modules.CalendarShowTime", L"Показывать время в календаре");
            toggle(L"Modules.WeatherFahrenheit", L"Температура в градусах Фаренгейта", false);
            choice(L"Modules.WeatherAnimation", L"Анимация погоды",
                   {L"all", L"expanded", L"off"},
                   {L"Везде", L"Только в раскрытой сцене", L"Отключена"}, L"all");
            info(L"«Только календарь» — отдельная сцена Calendar, сцена Weather скрыта.\n«Только погода» — отдельная сцена Weather, сцена Calendar скрыта.\n«Календарь + погода» — две отдельные сцены: Calendar, сразу за ней Weather.\nРежим общий для всех мониторов, сохраняется после перезапуска и не меняет стиль часов Watch.");
            info(L"Погодная сцена и погодный циферблат Watch используют один общий погодный модуль и кэш.\nВключение сцен целиком — переключатель «Calendar / Weather» на вкладке «Сцены».");
            break;
        case PageDeskTimer:
            choice(L"Modules.TimerProfile", L"Профиль",
                   {L"pomodoro", L"deep", L"long", L"custom"},
                   {L"Pomodoro 25/5", L"Deep Work 50/10", L"Long Focus 90/15", L"Пользовательский"}, L"pomodoro");
            number(L"Modules.PomodoroWorkMinutes", L"Работа, мин", 1, 180, 1, 25);
            number(L"Modules.PomodoroBreakMinutes", L"Короткий перерыв, мин", 1, 60, 1, 5);
            number(L"Modules.PomodoroLongBreakMinutes", L"Длинный перерыв, мин", 0, 90, 1, 15);
            number(L"Modules.PomodoroCycles", L"Рабочих циклов до длинного перерыва", 1, 12, 1, 4);
            toggle(L"Modules.TimerSound", L"Звуковой сигнал по завершении интервала");
            info(g_hooks.timerStatus ? g_hooks.timerStatus() : std::wstring(L"DeskTimer недоступен"));
            button(PageAction::TimerPrimary, g_hooks.timerPrimaryLabel ? g_hooks.timerPrimaryLabel().c_str() : L"Старт");
            button(PageAction::TimerSkip, L"Пропустить интервал");
            button(PageAction::TimerReset, L"Сбросить таймер", true);
            info(g_hooks.timerStats ? g_hooks.timerStats() : std::wstring(L"Статистика недоступна"));
            info(L"Запуск: кнопка «Старт» здесь или на сцене «DeskTimer» в острове.\nСеанс и время окончания сохраняются: после перезапуска таймер продолжает идти.");
            break;
        case PageFiles:
            choice(L"Modules.FileTrayStorageMode", L"Хранение файлов",
                   {L"links", L"internal"}, {L"Ссылки на оригиналы", L"Внутренние копии"}, L"links");
            number(L"Modules.FileTrayMaxItems", L"Максимум файлов", 1, 25, 1, 10);
            toggle(L"Modules.FileTrayPersist", L"Сохранять Files после перезапуска");
            info(L"Files — отдельная сцена для временного хранения файлов и папок.\n«Ссылки» не копируют файлы; «Внутренние копии» хранят копии в DeskPulse и удаляют только их при удалении из списка.");
            info(L"Файлы можно добавлять кнопкой, вставкой из буфера или перетаскиванием;\nстроки можно перетаскивать в Проводник для дальнейшей работы.");
            break;
        case PageClipboard:
            number(L"Modules.ClipboardMaxItems", L"Максимум записей", 1, 20, 1, 20);
            toggle(L"Modules.ClipboardSaveImages", L"Сохранять изображения");
            edit(L"Modules.ClipboardExcludedApps", L"Не сохранять из приложений (через запятую)");
            {
                PageRow r; r.type = PageRowType::Button; r.action = PageAction::ClearClipboard;
                r.label = L"Очистить историю"; r.value = L"Очистить историю"; r.danger = true;
                g_pageRows.push_back(std::move(r));
            }
            info(L"Clipboard — отдельная сцена истории буфера обмена.\nКлик по строке возвращает содержимое в буфер, Shift+клик добавляет запись в избранное, файлы можно перетаскивать в Проводник.");
            info(L"История хранится локально.\nОтключение сцены Clipboard останавливает захват, но не удаляет сохранённые записи.");
            break;
        case PageUpdates: {
            const DeskPulse::Updater::View v = DeskPulse::Updater::MakeView();
            toggle(L"Updater.AutoCheck", L"Автоматически проверять обновления раз в месяц");
            info(L"Установленная версия: " + v.installed);
            info(L"Текущий рабочий EXE: " + v.installedPath);
            info(L"Последняя успешная проверка: " + v.lastCheck);
            info(L"Последняя попытка: " + v.lastAttempt + L" · " + v.status);
            if (!v.message.empty()) info(v.message);
            if (v.hasUpdate) {
                info(L"Доступный релиз: " + v.releaseLine);
                info(L"Источник: " + v.sourceLine + L" · только официальные GitHub Releases, стабильные версии");
                info(v.hashLine);
                info(L"Изменения: " + v.notes);
            } else {
                info(L"Источник: github.com/DeskHunt/DeskPulse (HTTPS)");
            }
            if (v.readyToInstall && !v.downloadedPath.empty()) {
                info(v.downloadedLine);
            }
            if (!v.installResult.empty()) info(v.installResult);
            {
                PageRow r; r.type = PageRowType::Button; r.action = PageAction::UpdateCheck;
                r.label = v.checking ? L"Проверка…" : L"Проверить обновления";
                r.value = r.label;
                g_pageRows.push_back(std::move(r));
            }
            if (v.hasUpdate) {
                if (v.downloading) {
                    PageRow cancel; cancel.type = PageRowType::Button; cancel.action = PageAction::UpdateCancelDownload;
                    cancel.label = v.cancelRequested ? L"Отмена…" : L"Отменить загрузку";
                    cancel.value = cancel.label; cancel.danger = true;
                    g_pageRows.push_back(std::move(cancel));
                } else {
                    PageRow r; r.type = PageRowType::Button; r.action = PageAction::UpdateDownload;
                    r.label = L"Скачать обновление";
                    r.value = r.label;
                    g_pageRows.push_back(std::move(r));
                }
                PageRow open; open.type = PageRowType::Button; open.action = PageAction::UpdateOpenRelease;
                open.label = L"Открыть страницу релиза на GitHub"; open.value = open.label;
                g_pageRows.push_back(std::move(open));
            }
            if (v.installing) {
                info(L"Установка: помощник подготовлен, выполняется замена EXE и запуск новой версии…");
            } else if (v.canInstall && v.readyToInstall) {
                PageRow r; r.type = PageRowType::Button; r.action = PageAction::UpdateInstall;
                r.label = L"Установить обновление…"; r.value = r.label;
                g_pageRows.push_back(std::move(r));
            }
            info(L"Автоматическая проверка только узнаёт о новой версии и никогда не скачивает и не устанавливает её.\nЗагрузка начинается только по кнопке в «Загрузки»; установка — только после отдельного подтверждения и проверки SHA-256.");
            break;
        }
        default: break;
    }

    // Vertical layout of the generic rows.
    float y = 90.0f;
    for (PageRow& r : g_pageRows) {
        int lines = 1;
        if (r.type == PageRowType::Info) for (wchar_t c : r.label) if (c == L'\n') ++lines;
        float hDip = r.compact ? 24.0f : (r.type == PageRowType::Info) ? (lines > 1 ? 52.0f : 34.0f) : 34.0f;
        if (r.type == PageRowType::BatteryAlerts) {
            r.expanded = g_batteryAlertsPinned || g_batteryAlertsHoverOpen;
            hDip = r.expanded ? kBatteryAlertsExpandedH : kBatteryAlertsHeaderH;
        }
        r.rect = Rc(24.0f, y, 1096.0f, y + hDip);
        const D2D1_RECT_F& px = r.rect;
        const float cy = (px.top + px.bottom) * 0.5f;
        const float left = px.left, right = px.right;
        if (r.type == PageRowType::Toggle) {
            r.cbRect = D2D1::RectF(right - P(34.0f), cy - P(10.0f), right - P(14.0f), cy + P(10.0f));
        } else if (r.type == PageRowType::Number) {
            r.plusRect = D2D1::RectF(right - P(44.0f), px.top + P(3.0f), right - P(12.0f), px.bottom - P(3.0f));
            r.minusRect = D2D1::RectF(right - P(90.0f), px.top + P(3.0f), right - P(58.0f), px.bottom - P(3.0f));
        } else if (r.type == PageRowType::Edit) {
            const float editL = left + P(500.0f);
            r.editRect = D2D1::RectF(editL, px.top + P(3.0f), right - P(12.0f), px.bottom - P(3.0f));
            g_genericEditRect = r.editRect;
            g_genericEditKey = r.key;
            g_genericEditActive = true;
        } else if (r.type == PageRowType::Choice) {
            r.choiceRect = D2D1::RectF(right - P(330.0f), px.top + P(4.0f), right - P(12.0f), px.bottom - P(4.0f));
        } else if (r.type == PageRowType::BatteryAlerts) {
            g_batteryAlertsHeaderRect = Rc(24.0f, y, 1096.0f, y + kBatteryAlertsHeaderH);
            g_batteryAlertsRegionRect = r.rect;
            if (r.expanded) {
                const float bodyTop = y + kBatteryAlertsHeaderH;
                const float row1 = bodyTop + 8.0f;
                const float row2 = bodyTop + 42.0f;
                const float col1 = 40.0f;
                const float col2 = 560.0f;
                // 0 header toggle (handled by HitTest before sub-rects)
                // 1 low toggle, 2 low -, 3 low +, 4 critical toggle,
                // 5 critical -, 6 critical +, 7 charger connect, 8 disconnect
                r.lowToggleRect = Rc(col1, row1, col1 + 320.0f, row1 + 24.0f);
                r.lowMinusRect = Rc(col1 + 352.0f, row1, col1 + 378.0f, row1 + 24.0f);
                r.lowPlusRect = Rc(col1 + 448.0f, row1, col1 + 474.0f, row1 + 24.0f);
                r.critToggleRect = Rc(col2, row1, col2 + 320.0f, row1 + 24.0f);
                r.critMinusRect = Rc(col2 + 352.0f, row1, col2 + 378.0f, row1 + 24.0f);
                r.critPlusRect = Rc(col2 + 448.0f, row1, col2 + 474.0f, row1 + 24.0f);
                r.connectToggleRect = Rc(col1, row2, col1 + 500.0f, row2 + 24.0f);
                r.disconnectToggleRect = Rc(col2, row2, col2 + 500.0f, row2 + 24.0f);
            }
        }
        y += hDip + (r.compact ? 1.0f : 5.0f);
    }
    if (g_edit2 && g_genericEditActive && g_edit2LoadedKey != g_genericEditKey) {
        SetWindowTextW(g_edit2, GetStr(g_genericEditKey.c_str(), L"").c_str());
        g_edit2LoadedKey = g_genericEditKey;
    }
}

inline void ApplyTimerProfile(const std::wstring& profile) {
    PushSetting(L"Modules.TimerProfile", profile);
    if (profile == L"pomodoro") {
        PushSetting(L"Modules.PomodoroWorkMinutes", L"25");
        PushSetting(L"Modules.PomodoroBreakMinutes", L"5");
        PushSetting(L"Modules.PomodoroLongBreakMinutes", L"15");
        PushSetting(L"Modules.PomodoroCycles", L"4");
    } else if (profile == L"deep") {
        PushSetting(L"Modules.PomodoroWorkMinutes", L"50");
        PushSetting(L"Modules.PomodoroBreakMinutes", L"10");
        PushSetting(L"Modules.PomodoroLongBreakMinutes", L"15");
        PushSetting(L"Modules.PomodoroCycles", L"4");
    } else if (profile == L"long") {
        PushSetting(L"Modules.PomodoroWorkMinutes", L"90");
        PushSetting(L"Modules.PomodoroBreakMinutes", L"15");
        PushSetting(L"Modules.PomodoroLongBreakMinutes", L"20");
        PushSetting(L"Modules.PomodoroCycles", L"2");
    }
}

inline bool IsSceneToggleKey(const std::wstring& key);
inline void LoadRowsFromStore();
inline bool IsSceneActiveKind(const std::wstring& kind);
inline void BuildVisibleRows();
inline void ComputeLayoutForRowGeometryOnly();

inline void HandleGenericClick(int rowIndex, int sub) {
    BuildPageRows();
    if (rowIndex < 0 || rowIndex >= static_cast<int>(g_pageRows.size())) return;
    const PageRow r = g_pageRows[static_cast<size_t>(rowIndex)];
    if (r.type == PageRowType::BatteryAlerts) {
        // 0 header (pin toggle), 1 low on/off, 2/3 low -/+, 4 critical on/off,
        // 5/6 critical -/+, 7 charger connected, 8 charger disconnected.
        auto toggleKey = [&](const wchar_t* key, bool def) {
            PushSetting(key, GetBool(key, def) ? L"0" : L"1");
        };
        auto setLow = [&](int low) {
            low = BatteryCore::ClampLowThreshold(low);
            PushSetting(L"Modules.BatteryLowPercent", std::to_wstring(low));
            const int crit = GetInt(L"Modules.BatteryCriticalPercent", BatteryCore::kCriticalThresholdDefault);
            const int fixed = BatteryCore::ClampCriticalThreshold(low, crit);
            if (fixed != crit) PushSetting(L"Modules.BatteryCriticalPercent", std::to_wstring(fixed));
        };
        auto setCritical = [&](int crit) {
            const int low = BatteryCore::ClampLowThreshold(
                GetInt(L"Modules.BatteryLowPercent", BatteryCore::kLowThresholdDefault));
            crit = BatteryCore::ClampCriticalThreshold(low, crit);
            PushSetting(L"Modules.BatteryCriticalPercent", std::to_wstring(crit));
        };
        switch (sub) {
            case 0:
                g_batteryAlertsPinned = !g_batteryAlertsPinned;
                // A click on the header pins/unpins it; while the pointer is
                // still on the header the hover state keeps it open.
                g_batteryAlertsHoverOpen = InRect(g_batteryAlertsHeaderRect, g_mouse.x, g_mouse.y);
                BuildPageRows();
                break;
            case 1: toggleKey(L"Modules.BatteryNotifyLow", true); break;
            case 2:
                setLow(GetInt(L"Modules.BatteryLowPercent", BatteryCore::kLowThresholdDefault) - 5);
                break;
            case 3:
                setLow(GetInt(L"Modules.BatteryLowPercent", BatteryCore::kLowThresholdDefault) + 5);
                break;
            case 4: toggleKey(L"Modules.BatteryNotifyCritical", true); break;
            case 5:
                setCritical(GetInt(L"Modules.BatteryCriticalPercent", BatteryCore::kCriticalThresholdDefault) - 1);
                break;
            case 6:
                setCritical(GetInt(L"Modules.BatteryCriticalPercent", BatteryCore::kCriticalThresholdDefault) + 1);
                break;
            case 7: toggleKey(L"Modules.BatteryNotifyChargerConnect", false); break;
            case 8: toggleKey(L"Modules.BatteryNotifyChargerDisconnect", false); break;
            default: break;
        }
        return;
    }
    switch (r.action) {
        case PageAction::Toggle: {
            const std::wstring diskPrefix = L"Modules.HardwareDiskDrive@";
            if (r.key.rfind(diskPrefix, 0) == 0) {
                const wchar_t letter = static_cast<wchar_t>(towlower(r.key[diskPrefix.size()]));
                std::vector<std::wstring> ids, labels;
                CollectFixedDrives(ids, labels);
                const std::wstring cur = GetStr(L"Modules.HardwareDiskDrive", L"all");
                std::wstring letters;
                if (DiskSelectionIsAll(cur)) {
                    for (const std::wstring& id : ids) if (!id.empty()) letters.push_back(id[0]);
                } else if (_wcsicmp(cur.c_str(), L"none") != 0) {
                    for (wchar_t c : cur) {
                        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
                        if (c >= L'a' && c <= L'z') letters.push_back(c);
                    }
                }
                const size_t pos = letters.find(letter);
                if (pos == std::wstring::npos) letters.push_back(letter);
                else letters.erase(pos, 1);
                std::sort(letters.begin(), letters.end());
                letters.erase(std::unique(letters.begin(), letters.end()), letters.end());
                bool allKnown = !ids.empty();
                for (const std::wstring& id : ids) {
                    if (!id.empty() && letters.find(id[0]) == std::wstring::npos) { allKnown = false; break; }
                }
                if (letters.empty()) {
                    PushSetting(L"Modules.HardwareDiskDrive", L"none");
                } else if (allKnown && letters.size() == ids.size()) {
                    PushSetting(L"Modules.HardwareDiskDrive", L"all");
                } else {
                    std::wstring joined;
                    for (size_t i = 0; i < letters.size(); ++i) {
                        if (i) joined.push_back(L',');
                        joined.push_back(letters[i]);
                    }
                    PushSetting(L"Modules.HardwareDiskDrive", joined);
                }
                break;
            }
            const bool next = !GetBool(r.key.c_str(), true);
            PushSetting(r.key.c_str(), next ? L"1" : L"0");
            if (!next && r.key == L"Modules.TimerModule" && g_hooks.timerReset) g_hooks.timerReset();
            // Availability is set here; the order list on "Основное" shows only
            // active scenes and updates immediately, without losing their order.
            if (IsSceneToggleKey(r.key)) LoadRowsFromStore();
            break;
        }
        case PageAction::SelectAllDisks:
            PushSetting(L"Modules.HardwareDiskDrive", L"all");
            break;
        case PageAction::SelectNoDisks:
            PushSetting(L"Modules.HardwareDiskDrive", L"none");
            break;
        case PageAction::Cycle: {
            // Choice rows never cycle on click: every click on the selector
            // opens the shared vertical dropdown, where the user picks one of
            // the visible options. (Repeat clicks on the field close the open
            // list through the dropdown hit-test path, without changing it.)
            if (r.type != PageRowType::Choice || r.options.empty()) break;
            g_dropChoiceRow = r;
            g_dropOpen = DropKind::GenericChoice;
            g_hot = 0;
            if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
            break;
        }
        case PageAction::Number: {
            int v = std::clamp(GetInt(r.key.c_str(), r.number), r.minV, r.maxV);
            v = std::clamp(v + (sub == 2 ? r.step : -r.step), r.minV, r.maxV);
            PushSetting(r.key.c_str(), std::to_wstring(v));
            if (r.key.find(L"Modules.Pomodoro") == 0) PushSetting(L"Modules.TimerProfile", L"custom");
            break;
        }
        case PageAction::ClearClipboard:
            if (g_hooks.clearClipboard) g_hooks.clearClipboard();
            g_dirty = true;
            break;
        case PageAction::TimerPrimary:
            if (g_hooks.timerPrimary) g_hooks.timerPrimary();
            break;
        case PageAction::TimerReset:
            if (g_hooks.timerReset) g_hooks.timerReset();
            break;
        case PageAction::TimerSkip:
            if (g_hooks.timerSkip) g_hooks.timerSkip();
            break;
        case PageAction::UpdateCheck:
            if (g_hooks.updateCheck) g_hooks.updateCheck();
            BuildPageRows();
            g_dirty = true;
            break;
        case PageAction::UpdateDownload:
            if (g_hooks.updateDownload) g_hooks.updateDownload();
            BuildPageRows();
            g_dirty = true;
            break;
        case PageAction::UpdateCancelDownload:
            if (g_hooks.updateCancelDownload) g_hooks.updateCancelDownload();
            BuildPageRows();
            g_dirty = true;
            break;
        case PageAction::UpdateInstall:
            if (g_hooks.updateInstall) g_hooks.updateInstall();
            break;
        case PageAction::UpdateOpenRelease:
            if (g_hooks.updateOpenRelease) g_hooks.updateOpenRelease();
            break;
        default:
            break;
    }
}

// ── device resources (Direct2D / DirectWrite) ────────────────────────────────
inline ComPtr<ID2D1Factory> g_d2d;
inline ComPtr<IDWriteFactory> g_dw;
inline ComPtr<ID2D1HwndRenderTarget> g_rt;
inline ComPtr<ID2D1SolidColorBrush> g_brush;
inline ComPtr<ID2D1StrokeStyle> g_roundStroke;
inline ComPtr<IDWriteTextFormat> g_fmtTitle, g_fmtH2, g_fmtBody, g_fmtBold;
inline ComPtr<IDWriteTextFormat> g_fmtSmall, g_fmtSmallBold, g_fmtBodyMid, g_fmtBoldMid, g_fmtSmallMid;
inline ComPtr<IDWriteTextFormat> g_fmtCenter, g_fmtBoldCenter, g_fmtSmallCenter, g_fmtSmallBoldCenter;
inline ComPtr<IDWriteTextFormat> g_fmtRight, g_fmtBoldRight, g_fmtSmallRight;

inline void EnsureFactories() {
    if (!g_d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory), nullptr,
                                  reinterpret_cast<void**>(g_d2d.GetAddressOf()));
    if (!g_dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(g_dw.GetAddressOf()));
    if (g_d2d && !g_roundStroke) {
        const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        g_d2d->CreateStrokeStyle(sp, nullptr, 0, &g_roundStroke);
    }
}

// Text formats bake their font size at creation, so they are rebuilt whenever
// the window's DPI scale changes.
inline void EnsureFormats() {
    static float builtScale = -1.0f;
    if (g_fmtTitle && std::fabs(builtScale - g_scale) < 0.001f) return;
    builtScale = g_scale;
    if (!g_dw) return;
    auto make = [](ComPtr<IDWriteTextFormat>& out, DWRITE_FONT_WEIGHT weight,
                   DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT par, float sizePx) {
        out.Reset();
        if (SUCCEEDED(g_dw->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, sizePx, L"ru-RU", &out)) && out) {
            out->SetTextAlignment(align);
            out->SetParagraphAlignment(par);
            out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    };
    const auto L = DWRITE_TEXT_ALIGNMENT_LEADING, Cn = DWRITE_TEXT_ALIGNMENT_CENTER, R = DWRITE_TEXT_ALIGNMENT_TRAILING;
    const auto M = DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
    const auto W = DWRITE_FONT_WEIGHT_NORMAL, SB = DWRITE_FONT_WEIGHT_SEMI_BOLD;
    const float s = g_scale;
    make(g_fmtTitle, SB, L, M, 27.0f * s);
    make(g_fmtH2, SB, L, M, 15.0f * s);
    make(g_fmtBody, W, L, M, 14.0f * s);
    make(g_fmtBold, SB, L, M, 14.0f * s);
    make(g_fmtSmall, W, L, M, 12.0f * s);
    make(g_fmtSmallBold, SB, L, M, 12.5f * s);
    make(g_fmtBodyMid, W, L, M, 14.0f * s);
    make(g_fmtBoldMid, SB, L, M, 14.0f * s);
    make(g_fmtSmallMid, W, L, M, 12.5f * s);
    make(g_fmtCenter, W, Cn, M, 14.0f * s);
    make(g_fmtBoldCenter, SB, Cn, M, 14.0f * s);
    make(g_fmtSmallCenter, W, Cn, M, 12.5f * s);
    make(g_fmtSmallBoldCenter, SB, Cn, M, 12.5f * s);
    make(g_fmtRight, W, R, M, 14.0f * s);
    make(g_fmtBoldRight, SB, R, M, 14.0f * s);
    make(g_fmtSmallRight, W, R, M, 12.5f * s);
}

inline ID2D1SolidColorBrush* Brush(const D2D1_COLOR_F& c) {
    if (!g_rt) return nullptr;
    if (!g_brush) g_rt->CreateSolidColorBrush(c, &g_brush);
    else g_brush->SetColor(c);
    return g_brush.Get();
}

inline void FillRRect(const D2D1_RECT_F& r, float radPx, const D2D1_COLOR_F& c) {
    if (auto* b = Brush(c)) g_rt->FillRoundedRectangle(D2D1::RoundedRect(r, radPx, radPx), b);
}
// Top-flat cutout with rounded bottom corners, used by the macOS / Windows
// notch preview cards in Settings.
inline void FillNotchPreview(const D2D1_RECT_F& r, float radPx, const D2D1_COLOR_F& c) {
    if (!g_d2d || !g_rt) return;
    auto* b = Brush(c);
    if (!b) return;
    ComPtr<ID2D1PathGeometry> geom;
    if (FAILED(g_d2d->CreatePathGeometry(&geom)) || !geom) return;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(geom->Open(&sink)) || !sink) return;
    float rr = std::min({radPx, (r.right - r.left) * 0.5f, (r.bottom - r.top) * 0.5f});
    if (rr < 0.0f) rr = 0.0f;
    sink->BeginFigure(D2D1::Point2F(r.left, r.top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(r.right, r.top));
    sink->AddLine(D2D1::Point2F(r.right, r.bottom - rr));
    if (rr > 0.0f) {
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(r.right - rr, r.bottom), D2D1::SizeF(rr, rr), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddLine(D2D1::Point2F(r.left + rr, r.bottom));
        sink->AddArc(D2D1::ArcSegment(
            D2D1::Point2F(r.left, r.bottom - rr), D2D1::SizeF(rr, rr), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    } else {
        sink->AddLine(D2D1::Point2F(r.left, r.bottom));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    sink->Close();
    g_rt->FillGeometry(geom.Get(), b);
}
inline void StrokeRRect(const D2D1_RECT_F& r, float radPx, const D2D1_COLOR_F& c, float widthPx) {
    if (auto* b = Brush(c)) g_rt->DrawRoundedRectangle(D2D1::RoundedRect(r, radPx, radPx), b, widthPx);
}
inline void FillRectC(const D2D1_RECT_F& r, const D2D1_COLOR_F& c) {
    if (auto* b = Brush(c)) g_rt->FillRectangle(r, b);
}
inline void DrawLineC(D2D1_POINT_2F a, D2D1_POINT_2F b, const D2D1_COLOR_F& c, float widthPx) {
    if (auto* br = Brush(c)) g_rt->DrawLine(a, b, br, widthPx, g_roundStroke.Get());
}
inline void DrawTxt(const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& c) {
    if (s.empty() || !fmt) return;
    if (auto* b = Brush(c)) g_rt->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), fmt, r, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
inline void DrawCircle(float cx, float cy, float rad, const D2D1_COLOR_F& c) {
    if (auto* b = Brush(c)) g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b);
}
inline void StrokeCircle(float cx, float cy, float rad, const D2D1_COLOR_F& c, float widthPx) {
    if (auto* b = Brush(c)) g_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), b, widthPx);
}

inline void DrawChevron(float cx, float cy, float half, bool up, bool down, const D2D1_COLOR_F& c, float widthPx) {
    if (up) {
        DrawLineC({cx - half, cy + half * 0.5f}, {cx, cy - half * 0.5f}, c, widthPx);
        DrawLineC({cx, cy - half * 0.5f}, {cx + half, cy + half * 0.5f}, c, widthPx);
    } else if (down) {
        DrawLineC({cx - half, cy - half * 0.5f}, {cx, cy + half * 0.5f}, c, widthPx);
        DrawLineC({cx, cy + half * 0.5f}, {cx + half, cy - half * 0.5f}, c, widthPx);
    }
}
inline void DrawArrowLeft(float cx, float cy, float half, const D2D1_COLOR_F& c, float widthPx) {
    DrawLineC({cx + half * 0.35f, cy - half}, {cx - half * 0.45f, cy}, c, widthPx);
    DrawLineC({cx - half * 0.45f, cy}, {cx + half * 0.35f, cy + half}, c, widthPx);
}
inline void DrawArrowRight(float cx, float cy, float half, const D2D1_COLOR_F& c, float widthPx) {
    DrawLineC({cx - half * 0.35f, cy - half}, {cx + half * 0.45f, cy}, c, widthPx);
    DrawLineC({cx + half * 0.45f, cy}, {cx - half * 0.35f, cy + half}, c, widthPx);
}

inline void DrawCheckbox(bool checked, bool enabled, const D2D1_RECT_F& box, const D2D1_COLOR_F& accent) {
    const float rad = box.right - box.left;
    if (checked) {
        D2D1_COLOR_F fill = accent;
        if (!enabled) fill.a = 0.50f;
        FillRRect(box, P(5.0f), fill);
        const float x = box.left, y = box.top, w = rad;
        D2D1_COLOR_F ink = AccentInk();
        ink.a = enabled ? 1.0f : 0.7f;
        const float sw = std::max(1.5f, P(2.2f));
        DrawLineC({x + w * 0.24f, y + w * 0.52f}, {x + w * 0.43f, y + w * 0.71f}, ink, sw);
        DrawLineC({x + w * 0.43f, y + w * 0.71f}, {x + w * 0.77f, y + w * 0.30f}, ink, sw);
    } else {
        FillRRect(box, P(5.0f), C(kColField));
        StrokeRRect(box, P(5.0f), enabled ? C(kColFieldBorder) : C(kColFieldBorder, 0.6f), std::max(1.0f, P(1.2f)));
    }
}

// ── layout ───────────────────────────────────────────────────────────────────
inline void UpdateScrollState() {
    const float scale = g_scale > 0.0f ? g_scale : 1.0f;
    const float hDip = g_clientH > 0 ? static_cast<float>(g_clientH) / scale : 944.0f;
    const float visibleBottom = hDip - kFooterReserveDip;
    g_scrollMax = std::max(0.0f, (kMainContentBottomDip - visibleBottom) * scale);
    if (g_page != 0) g_scrollY = 0.0f;
    else g_scrollY = std::clamp(g_scrollY, 0.0f, g_scrollMax);
}
inline float MainScrollDip() { return (g_page == 0 && g_scale > 0.0f) ? g_scrollY / g_scale : 0.0f; }
inline D2D1_RECT_F MainRc(float l, float t, float r, float b) {
    const float sy = MainScrollDip();
    return Rc(l, t - sy, r, b - sy);
}
inline bool InMainContentViewport(int y) {
    const float top = P(kContentTopDip);
    const float bottom = g_clientH > 0 ? static_cast<float>(g_clientH) - P(kFooterReserveDip) : 1.0e9f;
    return static_cast<float>(y) >= top && static_cast<float>(y) <= bottom;
}

// ── monitor selection helpers ────────────────────────────────────────────────
// The monitor list itself is cached by the overlay manager; the hook only
// copies that cache, so opening/painting Settings never enumerates displays.
inline void RefreshMonitorOptions() {
    g_monitorOptions.clear();
    if (g_hooks.listMonitors) g_monitorOptions = g_hooks.listMonitors();
}
inline bool MonitorSingleMode() {
    return _wcsicmp(GetStr(L"Appearance.MonitorMode", L"all").c_str(), L"single") == 0;
}
inline int MonitorOptionIndexForId(const std::wstring& id) {
    if (id.empty()) return -1;
    for (int i = 0; i < static_cast<int>(g_monitorOptions.size()); ++i) {
        if (g_monitorOptions[static_cast<size_t>(i)].id == id) return i;
    }
    return -1;
}
inline int PrimaryMonitorOptionIndex() {
    for (int i = 0; i < static_cast<int>(g_monitorOptions.size()); ++i) {
        if (g_monitorOptions[static_cast<size_t>(i)].primary) return i;
    }
    return g_monitorOptions.empty() ? -1 : 0;
}
// The index shown as selected: saved monitor if present, otherwise the safe
// fallback (primary available monitor). Sets g_monitorFallbackActive when the
// saved monitor is temporarily unavailable (the saved id itself is kept).
inline int EffectiveMonitorOptionIndex() {
    const std::wstring saved = GetStr(L"Appearance.MonitorId", L"");
    const int exact = MonitorOptionIndexForId(saved);
    g_monitorFallbackActive = false;
    if (exact >= 0) return exact;
    const int fallback = PrimaryMonitorOptionIndex();
    g_monitorFallbackActive = !saved.empty() && fallback >= 0 && g_monitorOptions[static_cast<size_t>(fallback)].id != saved;
    return fallback;
}
inline std::wstring EffectiveMonitorLabel() {
    const int idx = EffectiveMonitorOptionIndex();
    if (idx < 0) return L"Нет доступных мониторов";
    return g_monitorOptions[static_cast<size_t>(idx)].label;
}

inline void ComputeLayoutForRowGeometryOnly() {
    const float rowsTop = kRowsTopDip;
    for (int i = 0; i < kRowCount; ++i) {
        const float top = rowsTop + i * kRowHDip;
        const float bot = top + kRowHDip;
        const float cy = (top + bot) * 0.5f;
        g_rows[i].row = MainRc(582, top, 1086, bot);
        g_rows[i].up = MainRc(1008, cy - 14, 1038, cy + 14);
        g_rows[i].down = MainRc(1044, cy - 14, 1074, cy + 14);
    }
}

inline void ComputeLayout() {
    UpdateScrollState();
    const float scale = g_scale > 0.0f ? g_scale : 1.0f;
    const float hDip = g_clientH > 0 ? static_cast<float>(g_clientH) / scale : 944.0f;
    const float wDip = g_clientW > 0 ? static_cast<float>(g_clientW) / scale : 1120.0f;

    // Left column
    g_rcCardAppearance = MainRc(24, 82, 548, 310);
    g_rcCardStyle = MainRc(24, 324, 548, 456);
    g_rcCardSystem = MainRc(24, 470, 548, 650);
    g_rcCardInfo = MainRc(24, 664, 548, 770);
    // Right column
    g_rcCardTabs = MainRc(572, 82, 1096, 580);
    g_rcCardIsland = MainRc(572, 594, 1096, 948);

    g_rcBackdrop = MainRc(330, 122, 530, 154);
    g_rcTheme = MainRc(330, 160, 530, 192);
    g_rcIslandMode = MainRc(816, 634, 1076, 666);
    g_rcIslandPosition = MainRc(816, 674, 1076, 706);
    g_rcMonitorMode = MainRc(816, 714, 1076, 746);
    g_rcMonitorChoice = MainRc(816, 754, 1076, 786);
    g_rcMonitorChoiceVisible = MonitorSingleMode();
    RefreshMonitorOptions();
    if (g_rcMonitorChoiceVisible) {
        EffectiveMonitorOptionIndex();
    } else {
        g_monitorFallbackActive = false;
    }

    for (int i = 0; i < kAccentCount; ++i) {
        const float cx = SwatchCenterX(i);
        const float cy = (i < kSwatchPerRow) ? kSwatchRow0Y : kSwatchRow1Y;
        g_swatches[i] = MainRc(cx - 10.5f, cy - 10.5f, cx + 10.5f, cy + 10.5f);
    }

    g_rcOpacity = MainRc(42, 268, 530, 296);
    g_rcIslandShape = MainRc(42, 368, 530, 400);

    g_rcVolume = MainRc(42, 535, 530, 565);
    g_rcTopmost = MainRc(36, 574, 538, 604);
    g_rcAutostart = MainRc(36, 606, 538, 636);

    g_rcReset = MainRc(846, 532, 1076, 564);
    g_rcOffsetXMinus = MainRc(990, 808, 1022, 836);
    g_rcOffsetXPlus = MainRc(1036, 808, 1068, 836);
    g_rcOffsetYMinus = MainRc(990, 848, 1022, 876);
    g_rcOffsetYPlus = MainRc(1036, 848, 1068, 876);

    ComputeLayoutForRowGeometryOnly();

    g_rcSave = Rc(wDip - 154, hDip - 48, wDip - 24, hDip - 12);
    g_rcClose = Rc(wDip - 292, hDip - 48, wDip - 168, hDip - 12);

    // Settings page tabs in the header (ten compact tabs, one row).
    static const float kTabW[kPageCount] = {72.0f, 52.0f, 54.0f, 56.0f, 104.0f, 72.0f, 122.0f, 74.0f, 44.0f, 70.0f, 88.0f};
    float tabX = 196.0f;
    for (int i = 0; i < kPageCount; ++i) {
        g_pageTabs[i] = Rc(tabX, 38.0f, tabX + kTabW[i], 68.0f);
        tabX += kTabW[i] + 4.0f;
    }
}

// ── tab order helpers ────────────────────────────────────────────────────────
inline bool IsSceneToggleKey(const std::wstring& key) {
    return Scenes::IsSceneToggleKey(key);
}
inline bool IsSceneActiveKind(const std::wstring& kind) {
    const TabRowDef* d = FindRowDef(kind);
    if (!d) return false;
    return !d->toggleKey || GetBool(d->toggleKey, true);
}
inline bool IsPinnedSceneKind(const std::wstring& kind) {
    return kind == Scenes::Def(Scenes::Id::Watch).stableId;
}

// Visible rows are the active scenes in g_sceneOrder; disabled scenes keep
// their slot in g_sceneOrder so re-enabling restores their place and settings.
inline void BuildVisibleRows() {
    g_visibleRowCount = 0;
    for (const std::wstring& kind : g_sceneOrder) {
        if (!IsSceneActiveKind(kind) || !SceneKindShownInMode(kind) || g_visibleRowCount >= kRowCount) continue;
        const TabRowDef* def = FindRowDef(kind);
        RowUi& row = g_rows[g_visibleRowCount++];
        row = RowUi{};
        row.kind = kind;
        row.checked = (def && def->toggleKey) ? GetBool(def->toggleKey, true) : true;
    }
    for (int i = g_visibleRowCount; i < kRowCount; ++i) g_rows[i] = RowUi{};
    ComputeLayoutForRowGeometryOnly();
}

inline void WriteVisibleOrder() {
    NormalizeSceneOrderPair(g_sceneOrder);
    std::wstring joined;
    for (const std::wstring& kind : g_sceneOrder) {
        if (!IsVisibleKind(kind)) continue;
        if (!joined.empty()) joined += L",";
        joined += kind;
    }
    PushSetting(L"Modules.TabOrder", joined);
}

inline void MoveRow(int from, int to) {
    if (from < 0 || from >= g_visibleRowCount || to < 0 || to >= g_visibleRowCount || from == to) return;
    // Watch is pinned first while enabled: it cannot be moved down and no
    // other scene can be placed above it.
    const bool watchPinnedFirst = g_visibleRowCount > 0 && IsPinnedSceneKind(g_rows[0].kind);
    if (watchPinnedFirst) {
        if (from == 0) return;
        if (to == 0) to = 1;
        if (to == from) return;
    }
    std::vector<std::wstring> visible;
    visible.reserve(static_cast<size_t>(g_visibleRowCount));
    for (int i = 0; i < g_visibleRowCount; ++i) visible.push_back(g_rows[i].kind);
    const std::wstring moved = visible[static_cast<size_t>(from)];

    int posCalendar = -1, posWeather = -1;
    for (int i = 0; i < g_visibleRowCount; ++i) {
        if (visible[static_cast<size_t>(i)] == L"calendar") posCalendar = i;
        if (visible[static_cast<size_t>(i)] == L"weather") posWeather = i;
    }
    if (posCalendar >= 0 && posWeather >= 0) {
        // Combined Calendar + Weather mode shows both scenes; they move as one
        // locked block so Calendar always stays immediately before Weather.
        const int pairStart = std::min(posCalendar, posWeather);
        int target = to;
        if (moved == L"calendar" && to == posCalendar + 1 && to == posWeather) target = to + 1;  // pair down
        else if (moved == L"weather" && to == posWeather - 1 && to == posCalendar) target = to - 1;  // pair up
        int blockTarget = target > pairStart ? target - 1 : target;
        const int maxStart = g_visibleRowCount - 2;
        blockTarget = std::max(0, std::min(blockTarget, maxStart));
        if (watchPinnedFirst && blockTarget < 1) blockTarget = 1;
        if (blockTarget == pairStart) return;
        std::vector<std::wstring> withoutPair;
        withoutPair.reserve(visible.size() - 2);
        for (const std::wstring& kind : visible) {
            if (!IsCalendarWeatherKind(kind)) withoutPair.push_back(kind);
        }
        withoutPair.insert(withoutPair.begin() + blockTarget, L"calendar");
        withoutPair.insert(withoutPair.begin() + blockTarget + 1, L"weather");
        visible.swap(withoutPair);
    } else {
        // Single visible Calendar/Weather scene (other mode): move it normally;
        // the hidden partner follows via NormalizeSceneOrderPair below.
        visible.erase(visible.begin() + from);
        visible.insert(visible.begin() + to, moved);
    }

    // Put the reordered active kinds back into the slots they occupy in the
    // full scene order; disabled/hidden scenes keep their slots untouched.
    std::vector<size_t> activeSlots;
    for (size_t i = 0; i < g_sceneOrder.size(); ++i) {
        if (IsSceneActiveKind(g_sceneOrder[i])) activeSlots.push_back(i);
    }
    for (size_t i = 0; i < activeSlots.size() && i < visible.size(); ++i) {
        g_sceneOrder[activeSlots[i]] = visible[i];
    }
    NormalizeSceneOrderPair(g_sceneOrder);
    BuildVisibleRows();
    WriteVisibleOrder();
}

inline void ResetVisibleOrder() {
    g_sceneOrder.clear();
    for (Scenes::Id id : Scenes::DefaultOrder()) {
        g_sceneOrder.emplace_back(Scenes::Def(id).stableId);
    }
    BuildVisibleRows();
    WriteVisibleOrder();
}

// ── loading / saving UI state ────────────────────────────────────────────────
inline int FindOption(const NamedOption* opts, int count, const std::wstring& id, int def) {
    for (int i = 0; i < count; ++i) if (_wcsicmp(opts[i].id, id.c_str()) == 0) return i;
    return def;
}

inline void LoadRowsFromStore() {
    g_sceneOrder = FullTabOrderFromStore();
    BuildVisibleRows();
}

inline bool ShapeDisabled(int index) {
    if (index < 0 || index >= kShapeCount) return true;
    if (!kShapes[index].topOnly) return false;  // top-edge cutouts cannot be anchored to the bottom edge
    const std::wstring pos = GetStr(L"Appearance.Position", L"top-center");
    return pos.rfind(L"bottom", 0) == 0;
}
inline int ShapeIndexFromValue(const std::wstring& value) {
    for (int i = 0; i < kShapeCount; ++i) {
        if (_wcsicmp(kShapes[i].id, value.c_str()) == 0) return i;
    }
    return 0;
}
inline void SelectShape(int index) {
    if (index < 0 || index >= kShapeCount || ShapeDisabled(index)) return;
    g_shapeIndex = index;
    PushSetting(L"Appearance.ShapeStyle", kShapes[index].id);
}

// Shape currently shown in Settings: the stored Appearance.ShapeStyle, with
// legacy W11/Notch override fallback and the same bottom-position fallback the
// island renderer applies (top-edge cutouts fall back to their island form).
inline int EffectiveShapeIndex() {
    std::wstring shape = GetStr(L"Appearance.ShapeStyle", L"");
    if (shape.empty()) {
        if (GetInt(L"W11StyleOverride", -1) == 1) shape = L"w11";
        else if (GetInt(L"NotchStyleOverride", -1) == 1) shape = L"notch";
        else shape = L"pill";
    }
    int index = ShapeIndexFromValue(shape);
    if (ShapeDisabled(index)) index = (index == 3) ? 1 : 0;
    return index;
}

inline void LoadUiFromStore() {
    g_loading = true;
    g_backdropIndex = FindOption(kBackdrops, kBackdropCount, GetStr(L"Themes.BackdropMaterial", L"blur"), 0);
    g_themeIndex = FindOption(kBaseThemes, kThemeCount, GetStr(L"Themes.BaseTheme", L"dark"), 0);
    UpdatePalette();
    {
        const std::wstring accent = GetStr(L"Themes.AccentName", L"cyan");
        g_accentIndex = 0;
        for (int i = 0; i < kAccentCount; ++i) if (_wcsicmp(kAccents[i].id, accent.c_str()) == 0) g_accentIndex = i;
    }
    {
        const int override = GetInt(L"PillOpacityOverride", -1);
        g_opacity = override >= 0 ? override : GetInt(L"Appearance.PillOpacity", 100);
        g_opacity = std::clamp(g_opacity, 40, 100);
    }
    g_shapeIndex = EffectiveShapeIndex();
    const int vol = GetSystemVolumePercent();
    g_volume = vol >= 0 ? vol : 50;
    g_topmost = GetBool(L"Appearance.AlwaysOnTop", true);
    g_autostart = Autostart::IsEnabled();
    g_media = GetBool(L"Modules.Media", true);
    g_calTime = GetBool(L"Modules.CalendarShowTime", true);
    g_city = GetStr(L"Modules.WeatherCity", L"");
    LoadRowsFromStore();
    if (g_edit) SetWindowTextW(g_edit, g_city.c_str());
    g_loading = false;
}

inline void RefreshEditBrush() {
    if (g_editBrush) { DeleteObject(g_editBrush); g_editBrush = nullptr; }
    g_editBrush = CreateSolidBrush(ToColorRef(kColField));
}

inline void UpdateWindowChrome(HWND hwnd) {
    BOOL dark = g_lightTheme ? FALSE : TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark))))
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));
    const uint32_t rgb = kAccents[g_accentIndex].rgb;
    const COLORREF accent = ToColorRef(rgb);
    DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &accent, sizeof(accent));
    const COLORREF caption = ToColorRef(kColBg);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
    const COLORREF text = ToColorRef(kColText);
    DwmSetWindowAttribute(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &text, sizeof(text));
}

// Re-reads the visual theme/accent keys broadcast by the island's context menu
// while this window is open.
inline void ApplyExternalSetting(const std::wstring& key, const std::wstring& value) {
    if (key == L"Themes.BaseTheme") {
        g_themeIndex = FindOption(kBaseThemes, kThemeCount, value, g_themeIndex);
        UpdatePalette();
        if (g_wnd) {
            RefreshEditBrush();
            UpdateWindowChrome(g_wnd);
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
    } else if (key == L"Themes.AccentName") {
        for (int i = 0; i < kAccentCount; ++i) {
            if (_wcsicmp(kAccents[i].id, value.c_str()) == 0) { g_accentIndex = i; break; }
        }
        if (g_wnd) {
            UpdateWindowChrome(g_wnd);
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
    } else if (key == L"Appearance.ShapeStyle") {
        g_shapeIndex = ShapeIndexFromValue(value);
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    } else if (IsSceneToggleKey(key) || key == L"Modules.TabOrder" || key == L"Modules.CalendarWeatherMode") {
        // A mode change swaps the Calendar / Weather slot between its
        // registered Calendar, Weather and combined scene forms.
        LoadRowsFromStore();
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

// ── actions ──────────────────────────────────────────────────────────────────
inline void ApplyCityFromEdit() {
    if (!g_edit2 || g_genericEditKey.empty()) return;
    wchar_t buf[512] = {};
    GetWindowTextW(g_edit2, buf, ARRAYSIZE(buf));
    std::wstring value(buf);
    while (!value.empty() && (value.front() == L' ' || value.front() == L'\t')) value.erase(value.begin());
    while (!value.empty() && (value.back() == L' ' || value.back() == L'\t' || value.back() == L'\r' || value.back() == L'\n')) value.pop_back();
    if (value != GetStr(g_genericEditKey.c_str(), L"")) {
        PushSetting(g_genericEditKey.c_str(), value);
    }
    if (g_genericEditKey == L"Modules.WeatherCity") g_city = value;
}

inline void SaveAll() {
    ApplyCityFromEdit();
    Autostart::SetEnabled(g_autostart);
    WhCompat::Save();
    g_snapshot = SnapshotStore();
    g_dirty = false;
    // Other monitors keep their own in-memory copy: reload the file everywhere.
    BroadcastReloadToOverlays();
    g_savedFlashUntil = GetTickCount64() + 2600;
    if (g_wnd) {
        SetTimer(g_wnd, 1, 2700, nullptr);
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

inline void DiscardChanges() {
    if (g_dirty) {
        RestoreStore(g_snapshot);
        g_dirty = false;
        if (g_applyFn) g_applyFn();
        // Other instances previewed the unsaved values too: pull them back to disk.
        BroadcastReloadToOverlays();
    }
}

inline void CloseAndDiscard() {
    DiscardChanges();
    if (g_wnd) DestroyWindow(g_wnd);
}

inline void ToggleRow(int i) {
    if (i < 0 || i >= kRowCount) return;
    const TabRowDef* def = FindRowDef(g_rows[i].kind);
    if (!def || !def->toggleKey) return;  // Calendar is always shown
    g_rows[i].checked = !g_rows[i].checked;
    PushSetting(def->toggleKey, g_rows[i].checked ? L"1" : L"0");
}

inline void ChangeBackdrop(int delta) {
    g_backdropIndex = (g_backdropIndex + delta + kBackdropCount) % kBackdropCount;
    PushSetting(L"Themes.BackdropMaterial", kBackdrops[g_backdropIndex].id);
}
inline void SetThemeIndex(int idx) {
    if (idx < 0 || idx >= kThemeCount) return;
    g_themeIndex = idx;
    UpdatePalette();
    PushSetting(L"Themes.BaseTheme", kBaseThemes[g_themeIndex].id);
    if (g_wnd) {
        RefreshEditBrush();
        UpdateWindowChrome(g_wnd);
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}
inline void ChangeTheme(int delta) {
    SetThemeIndex((g_themeIndex + delta + kThemeCount) % kThemeCount);
}
inline void SelectAccent(int index) {
    if (index < 0 || index >= kAccentCount) return;
    g_accentIndex = index;
    PushSetting(L"Themes.AccentName", kAccents[g_accentIndex].id);
    if (g_wnd) {
        UpdateWindowChrome(g_wnd);
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

inline D2D1_RECT_F DropdownFieldRect(DropKind kind) {
    if (kind == DropKind::Backdrop) return g_rcBackdrop;
    if (kind == DropKind::Theme) return g_rcTheme;
    if (kind == DropKind::IslandMode) return g_rcIslandMode;
    if (kind == DropKind::IslandPosition) return g_rcIslandPosition;
    if (kind == DropKind::MonitorMode) return g_rcMonitorMode;
    if (kind == DropKind::MonitorChoice) return g_rcMonitorChoice;
    if (kind == DropKind::IslandShape) return g_rcIslandShape;
    if (kind == DropKind::GenericChoice) return g_dropChoiceRow.choiceRect;
    return D2D1::RectF();
}
inline int DropdownCount() {
    if (g_dropOpen == DropKind::Backdrop) return kBackdropCount;
    if (g_dropOpen == DropKind::Theme) return kThemeCount;
    if (g_dropOpen == DropKind::IslandMode) return kIslandModeCount;
    if (g_dropOpen == DropKind::IslandPosition) return kIslandPositionCount;
    if (g_dropOpen == DropKind::MonitorMode) return kMonitorModeCount;
    if (g_dropOpen == DropKind::MonitorChoice) return static_cast<int>(g_monitorOptions.size());
    if (g_dropOpen == DropKind::IslandShape) return kShapeCount;
    if (g_dropOpen == DropKind::GenericChoice) return static_cast<int>(g_dropChoiceRow.optionLabels.size());
    return 0;
}
inline const NamedOption* DropdownOptions() {
    if (g_dropOpen == DropKind::Backdrop) return kBackdrops;
    if (g_dropOpen == DropKind::Theme) return kBaseThemes;
    if (g_dropOpen == DropKind::IslandMode) return kIslandModes;
    if (g_dropOpen == DropKind::IslandPosition) return kIslandPositions;
    if (g_dropOpen == DropKind::MonitorMode) return kMonitorModes;
    if (g_dropOpen == DropKind::IslandShape) return kShapeOptions;
    return nullptr;  // MonitorChoice uses g_monitorOptions; GenericChoice uses its own row labels
}
inline int DropdownSelected() {
    if (g_dropOpen == DropKind::Backdrop) return g_backdropIndex;
    if (g_dropOpen == DropKind::Theme) return g_themeIndex;
    if (g_dropOpen == DropKind::IslandMode) return EffectiveStripMode();
    if (g_dropOpen == DropKind::IslandPosition) {
        const std::wstring cur = GetStr(L"Appearance.Position", L"top-center");
        for (int i = 0; i < kIslandPositionCount; ++i) {
            if (_wcsicmp(kIslandPositions[i].id, cur.c_str()) == 0) return i;
        }
        return 0;
    }
    if (g_dropOpen == DropKind::MonitorMode) return MonitorSingleMode() ? 1 : 0;
    if (g_dropOpen == DropKind::MonitorChoice) return EffectiveMonitorOptionIndex();
    if (g_dropOpen == DropKind::IslandShape) return EffectiveShapeIndex();
    if (g_dropOpen == DropKind::GenericChoice) {
        const int count = DropdownCount();
        return std::clamp(g_dropChoiceRow.choiceIndex, 0, std::max(0, count - 1));
    }
    return 0;
}
inline bool DropdownListRect(D2D1_RECT_F* out) {
    if (g_dropOpen == DropKind::None || !out) return false;
    const D2D1_RECT_F field = DropdownFieldRect(g_dropOpen);
    const float pad = P(4.0f), itemH = P(30.0f);
    const float listH = pad * 2.0f + itemH * DropdownCount();
    float top = field.bottom + P(4.0f);
    if (g_wnd && IsWindow(g_wnd)) {
        RECT cr{};
        GetClientRect(g_wnd, &cr);
        const float bottomLimit = static_cast<float>(cr.bottom) - P(8.0f);
        if (top + listH > bottomLimit) {
            const float above = field.top - P(4.0f) - listH;
            top = above >= P(8.0f) ? above : std::max(P(8.0f), bottomLimit - listH);
        }
    }
    *out = D2D1::RectF(field.left, top, field.right, top + listH);
    return true;
}
inline int DropdownItemAt(int x, int y) {
    D2D1_RECT_F list;
    if (!DropdownListRect(&list)) return -1;
    if (x < list.left || x > list.right || y < list.top || y > list.bottom) return -1;
    const float pad = P(4.0f), itemH = P(30.0f);
    const int idx = static_cast<int>((y - list.top - pad) / itemH);
    if (idx < 0 || idx >= DropdownCount()) return -1;
    return idx;
}
inline void CloseDropdown() {
    g_dropOpen = DropKind::None;
    g_hot = 0;
}
inline void ChooseDropdownItem(int idx) {
    if (g_dropOpen == DropKind::Backdrop) {
        if (idx >= 0 && idx < kBackdropCount && idx != g_backdropIndex) {
            g_backdropIndex = idx;
            PushSetting(L"Themes.BackdropMaterial", kBackdrops[g_backdropIndex].id);
        }
    } else if (g_dropOpen == DropKind::Theme) {
        if (idx >= 0 && idx < kThemeCount && idx != g_themeIndex) {
            SetThemeIndex(idx);
        }
    } else if (g_dropOpen == DropKind::IslandMode) {
        if (idx >= 0 && idx < kIslandModeCount) {
            // Keep the existing override contract: choosing a mode in Settings
            // writes Appearance.StripMode and clears the right-click override.
            bool changed = SetAndBroadcast(L"StripModeOverride", L"-1");
            changed |= SetAndBroadcast(L"StripModeOverrideBase", L"0");
            changed |= SetAndBroadcast(L"Appearance.StripMode", idx == 1 ? L"1" : L"0");
            if (changed) ApplyLive();
        }
    } else if (g_dropOpen == DropKind::IslandPosition) {
        if (idx >= 0 && idx < kIslandPositionCount) {
            const std::wstring id = kIslandPositions[idx].id;
            if (GetStr(L"Appearance.Position", L"top-center") != id) {
                PushSetting(L"Appearance.Position", id);
            }
        }
    } else if (g_dropOpen == DropKind::MonitorMode) {
        if (idx >= 0 && idx < kMonitorModeCount) {
            const bool wantSingle = idx == 1;
            bool changed = false;
            changed |= SetAndBroadcast(L"Appearance.MonitorMode", wantSingle ? L"single" : L"all");
            if (wantSingle) {
                // When entering single-monitor mode without a usable saved id,
                // persist the currently effective monitor (primary fallback).
                RefreshMonitorOptions();
                const int current = EffectiveMonitorOptionIndex();
                const std::wstring saved = GetStr(L"Appearance.MonitorId", L"");
                if (current >= 0 && MonitorOptionIndexForId(saved) < 0) {
                    changed |= SetAndBroadcast(L"Appearance.MonitorId",
                                               g_monitorOptions[static_cast<size_t>(current)].id);
                }
            }
            if (changed) ApplyLive();
        }
    } else if (g_dropOpen == DropKind::MonitorChoice) {
        RefreshMonitorOptions();
        if (idx >= 0 && idx < static_cast<int>(g_monitorOptions.size())) {
            const std::wstring id = g_monitorOptions[static_cast<size_t>(idx)].id;
            if (GetStr(L"Appearance.MonitorId", L"") != id) {
                PushSetting(L"Appearance.MonitorId", id);
            }
        }
    } else if (g_dropOpen == DropKind::IslandShape) {
        if (idx >= 0 && idx < kShapeCount && !ShapeDisabled(idx)) {
            SelectShape(idx);
        }
    } else if (g_dropOpen == DropKind::GenericChoice) {
        if (idx >= 0 && idx < static_cast<int>(g_dropChoiceRow.options.size())) {
            const std::wstring key = g_dropChoiceRow.key;
            const std::wstring id = g_dropChoiceRow.options[static_cast<size_t>(idx)];
            if (!key.empty()) {
                if (key == L"Modules.TimerProfile") ApplyTimerProfile(id);
                else PushSetting(key.c_str(), id);
            }
        }
    }
    CloseDropdown();
}

inline void AdjustIslandOffset(const wchar_t* key, int delta, int lo, int hi) {
    const int cur = std::clamp(GetInt(key, 0), lo, hi);
    const int next = std::clamp(cur + delta, lo, hi);
    if (next != cur) PushSetting(key, std::to_wstring(next));
}

inline void UpdateSliderFromX(int id, int x, bool final) {
    const D2D1_RECT_F& r = (id == ID_OPACITY) ? g_rcOpacity : g_rcVolume;
    const float t = std::clamp((x - r.left) / std::max(1.0f, r.right - r.left), 0.0f, 1.0f);
    const int minValue = (id == ID_OPACITY) ? 40 : 0;
    const int v = std::clamp(static_cast<int>(std::lround(minValue + t * (100 - minValue))), minValue, 100);
    if (id == ID_OPACITY) {
        if (v != g_opacity) {
            g_opacity = v;
            bool changed = SetAndBroadcast(L"Appearance.PillOpacity", std::to_wstring(g_opacity));
            // An explicit slider value replaces the quick right-click preset.
            changed |= SetAndBroadcast(L"PillOpacityOverride", L"-1");
            if (changed) ApplyThrottled();
        }
        if (final) ApplyLive();
    } else {
        if (v != g_volume) {
            g_volume = v;
            static ULONGLONG last = 0;
            const ULONGLONG now = GetTickCount64();
            if (final || now - last >= 40) {
                last = now;
                SetSystemVolumePercent(g_volume);
            }
        }
        if (final) SetSystemVolumePercent(g_volume);
    }
}

// ── hit testing ──────────────────────────────────────────────────────────────
inline int HitTest(int x, int y) {
    if (g_dropOpen != DropKind::None) {
        const int idx = DropdownItemAt(x, y);
        return idx >= 0 ? ID_DROPDOWN_ITEM_BASE + idx : ID_NONE;
    }
    for (int i = 0; i < kPageCount; ++i) {
        if (InRect(g_pageTabs[i], x, y)) return PageTabId(i);
    }
    // Footer buttons work on every page.
    if (InRect(g_rcSave, x, y)) return ID_SAVE;
    if (InRect(g_rcClose, x, y)) return ID_CLOSE;
    if (g_page != 0) {
        BuildPageRows();
        for (int i = 0; i < static_cast<int>(g_pageRows.size()); ++i) {
            const PageRow& r = g_pageRows[static_cast<size_t>(i)];
            if (!InRect(r.rect, x, y)) continue;
            if (r.type == PageRowType::Number) {
                if (InRect(r.minusRect, x, y)) return GenericRowId(i, 1);
                if (InRect(r.plusRect, x, y)) return GenericRowId(i, 2);
                return ID_NONE;
            }
            if (r.type == PageRowType::Edit) return ID_NONE;  // handled by the native edit control
            if (r.type == PageRowType::Info) return ID_NONE;
            if (r.type == PageRowType::BatteryAlerts) {
                if (r.expanded) {
                    if (InRect(r.lowToggleRect, x, y)) return GenericRowId(i, 1);
                    if (InRect(r.lowMinusRect, x, y)) return GenericRowId(i, 2);
                    if (InRect(r.lowPlusRect, x, y)) return GenericRowId(i, 3);
                    if (InRect(r.critToggleRect, x, y)) return GenericRowId(i, 4);
                    if (InRect(r.critMinusRect, x, y)) return GenericRowId(i, 5);
                    if (InRect(r.critPlusRect, x, y)) return GenericRowId(i, 6);
                    if (InRect(r.connectToggleRect, x, y)) return GenericRowId(i, 7);
                    if (InRect(r.disconnectToggleRect, x, y)) return GenericRowId(i, 8);
                    // The body padding / text is not clickable; the header is.
                    if (!InRect(g_batteryAlertsHeaderRect, x, y)) return ID_NONE;
                }
                return GenericRowId(i, 0);
            }
            // Choice rows open their dropdown only from the selector field.
            if (r.type == PageRowType::Choice) return InRect(r.choiceRect, x, y) ? GenericRowId(i, 0) : ID_NONE;
            return GenericRowId(i, 0);
        }
        return ID_NONE;
    }
    if (InRect(g_rcSave, x, y)) return ID_SAVE;
    if (InRect(g_rcClose, x, y)) return ID_CLOSE;
    if (!InMainContentViewport(y)) return ID_NONE;
    if (InRect(g_rcIslandMode, x, y)) return ID_ISLAND_MODE_FIELD;
    if (InRect(g_rcIslandPosition, x, y)) return ID_ISLAND_POS_FIELD;
    if (InRect(g_rcMonitorMode, x, y)) return ID_MONITOR_MODE_FIELD;
    if (MonitorSingleMode() && InRect(g_rcMonitorChoice, x, y)) return ID_MONITOR_CHOICE_FIELD;
    if (InRect(g_rcOffsetXMinus, x, y)) return ID_OFFSET_X_MINUS;
    if (InRect(g_rcOffsetXPlus, x, y)) return ID_OFFSET_X_PLUS;
    if (InRect(g_rcOffsetYMinus, x, y)) return ID_OFFSET_Y_MINUS;
    if (InRect(g_rcOffsetYPlus, x, y)) return ID_OFFSET_Y_PLUS;
    if (InRect(g_rcBackdrop, x, y)) return ID_BACKDROP_FIELD;
    if (InRect(g_rcTheme, x, y)) return ID_THEME_FIELD;
    if (InRect(g_rcIslandShape, x, y)) return ID_ISLAND_SHAPE_FIELD;
    for (int i = 0; i < kAccentCount; ++i) {
        if (InRect(g_swatches[i], x, y)) return ID_SWATCH_BASE + i;
    }
    if (InRect(g_rcOpacity, x, y)) return ID_OPACITY;
    if (InRect(g_rcVolume, x, y)) return ID_VOLUME;
    if (InRect(g_rcTopmost, x, y)) return ID_TOPMOST;
    if (InRect(g_rcAutostart, x, y)) return ID_AUTOSTART;
    if (InRect(g_rcReset, x, y)) return ID_RESET;
    for (int i = 0; i < g_visibleRowCount; ++i) {
        if (!InRect(g_rows[i].row, x, y)) continue;
        if (InRect(g_rows[i].up, x, y)) return RowId(i, 2);
        if (InRect(g_rows[i].down, x, y)) return RowId(i, 3);
        return RowId(i, 0);
    }
    return ID_NONE;
}

// Switches the visible settings page in the already-open window without
// touching the snapshot/draft, so an external "Настройки…" request never
// discards unsaved edits.
inline void SwitchPage(int page) {
    if (page < 0 || page >= kPageCount) page = 0;
    g_page = page;
    g_scrollY = 0.0f;
    g_edit2LoadedKey.clear();
    CloseDropdown();
    g_hot = 0;
    g_dropOpen = DropKind::None;
    g_batteryAlertsPinned = false;
    g_batteryAlertsHoverOpen = false;
    g_batteryAlertsMouseTracked = false;
    BuildPageRows();
    if (g_page == 0) LoadRowsFromStore();
    if (g_wnd && IsWindow(g_wnd)) InvalidateRect(g_wnd, nullptr, FALSE);
}

inline void HandleClick(int id, int x, int y) {
    if (g_dropOpen != DropKind::None) {
        if (id >= ID_DROPDOWN_ITEM_BASE && id < ID_DROPDOWN_ITEM_BASE + DropdownCount()) {
            ChooseDropdownItem(id - ID_DROPDOWN_ITEM_BASE);
        } else {
            CloseDropdown();
        }
        return;
    }
    if (id >= 400 && id < 400 + kPageCount) {
        SwitchPage(id - 400);
        return;
    }
    if (id >= 500) {
        HandleGenericClick((id - 500) / 10, (id - 500) % 10);
        return;
    }
    if (id == ID_SAVE) { SaveAll(); return; }
    if (id == ID_CLOSE) { CloseAndDiscard(); return; }
    if (id == ID_BACKDROP_FIELD) {
        g_dropOpen = (g_dropOpen == DropKind::Backdrop) ? DropKind::None : DropKind::Backdrop;
        g_hot = 0;
        return;
    }
    if (id == ID_THEME_FIELD) {
        g_dropOpen = (g_dropOpen == DropKind::Theme) ? DropKind::None : DropKind::Theme;
        g_hot = 0;
        return;
    }
    if (id == ID_ISLAND_SHAPE_FIELD) {
        g_dropOpen = (g_dropOpen == DropKind::IslandShape) ? DropKind::None : DropKind::IslandShape;
        g_hot = 0;
        return;
    }
    if (id == ID_ISLAND_MODE_FIELD) {
        g_dropOpen = (g_dropOpen == DropKind::IslandMode) ? DropKind::None : DropKind::IslandMode;
        g_hot = 0;
        return;
    }
    if (id == ID_ISLAND_POS_FIELD) {
        g_dropOpen = (g_dropOpen == DropKind::IslandPosition) ? DropKind::None : DropKind::IslandPosition;
        g_hot = 0;
        return;
    }
    if (id == ID_MONITOR_MODE_FIELD) {
        g_dropOpen = (g_dropOpen == DropKind::MonitorMode) ? DropKind::None : DropKind::MonitorMode;
        g_hot = 0;
        return;
    }
    if (id == ID_MONITOR_CHOICE_FIELD) {
        if (!MonitorSingleMode()) return;
        RefreshMonitorOptions();
        g_dropOpen = (g_dropOpen == DropKind::MonitorChoice) ? DropKind::None : DropKind::MonitorChoice;
        g_hot = 0;
        return;
    }
    if (id == ID_OFFSET_X_MINUS) { AdjustIslandOffset(L"Appearance.OffsetX", -5, -600, 600); return; }
    if (id == ID_OFFSET_X_PLUS) { AdjustIslandOffset(L"Appearance.OffsetX", 5, -600, 600); return; }
    if (id == ID_OFFSET_Y_MINUS) { AdjustIslandOffset(L"Appearance.OffsetY", -5, -200, 400); return; }
    if (id == ID_OFFSET_Y_PLUS) { AdjustIslandOffset(L"Appearance.OffsetY", 5, -200, 400); return; }
    if (id >= ID_SWATCH_BASE && id < ID_SWATCH_BASE + kAccentCount) { SelectAccent(id - ID_SWATCH_BASE); return; }
    if (id == ID_OPACITY || id == ID_VOLUME) {
        g_activeSlider = id;
        SetCapture(g_wnd);
        UpdateSliderFromX(id, x, false);
        return;
    }
    if (id == ID_TOPMOST) {
        g_topmost = !g_topmost;
        PushSetting(L"Appearance.AlwaysOnTop", g_topmost ? L"1" : L"0");
        return;
    }
    if (id == ID_AUTOSTART) { g_autostart = !g_autostart; g_dirty = true; return; }
    if (id == ID_RESET) { ResetVisibleOrder(); return; }
    if (id >= ID_ROW_BASE) {
        const int row = (id - ID_ROW_BASE) / 10;
        const int sub = (id - ID_ROW_BASE) % 10;
        if (row < 0 || row >= g_visibleRowCount) return;
        if (sub == 2) { MoveRow(row, row - 1); return; }
        if (sub == 3) { MoveRow(row, row + 1); return; }
        if (sub == 0) {
            if (IsPinnedSceneKind(g_rows[row].kind)) return;  // Watch stays first
            g_dragRow = row;
            g_dragStart = {x, y};
            g_dragMoved = false;
            SetCapture(g_wnd);
        }
    }
}

// ── editing the city box ─────────────────────────────────────────────────────
inline void UpdateEditGeometry(HWND hwnd) {
    const int dpi = static_cast<int>(std::lround(96.0f * g_scale));
    HFONT f = CreateFontW(-MulDiv(11, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                          L"Segoe UI");
    if (f) {
        if (g_editFont) DeleteObject(g_editFont);
        g_editFont = f;
        if (g_edit) SendMessageW(g_edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_editFont), TRUE);
        if (g_edit2) SendMessageW(g_edit2, WM_SETFONT, reinterpret_cast<WPARAM>(g_editFont), TRUE);
    }
    if (g_edit) ShowWindow(g_edit, SW_HIDE);
    if (g_edit2) {
        if (g_genericEditActive && g_dropOpen == DropKind::None && g_genericEditRect.right > g_genericEditRect.left) {
            const int x = static_cast<int>(std::lround(g_genericEditRect.left + P(2.0f)));
            const int y = static_cast<int>(std::lround(g_genericEditRect.top + P(1.5f)));
            const int w = static_cast<int>(std::lround(g_genericEditRect.right - g_genericEditRect.left - P(4.0f)));
            const int h = static_cast<int>(std::lround(g_genericEditRect.bottom - g_genericEditRect.top - P(3.0f)));
            MoveWindow(g_edit2, x, y, std::max(10, w), std::max(10, h), TRUE);
            ShowWindow(g_edit2, SW_SHOW);
        } else {
            ShowWindow(g_edit2, SW_HIDE);
        }
    }
    (void)hwnd;
}

inline LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    switch (msg) {
        case WM_KEYDOWN:
            if (wParam == VK_RETURN) {
                if (g_wnd) SetFocus(g_wnd);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                SetWindowTextW(hwnd, g_city.c_str());
                if (g_wnd) SetFocus(g_wnd);
                return 0;
            }
            break;
        case WM_CHAR:
            if (wParam == VK_RETURN || wParam == 27) return 0;
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, EditSubclassProc, 1);
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

inline LRESULT CALLBACK Edit2SubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    switch (msg) {
        case WM_KEYDOWN:
            if (wParam == VK_RETURN) {
                if (g_wnd) SetFocus(g_wnd);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (!g_genericEditKey.empty()) {
                    SetWindowTextW(hwnd, GetStr(g_genericEditKey.c_str(), L"").c_str());
                }
                if (g_wnd) SetFocus(g_wnd);
                return 0;
            }
            break;
        case WM_CHAR:
            if (wParam == VK_RETURN || wParam == 27) return 0;
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, Edit2SubclassProc, 2);
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

// ── painting ─────────────────────────────────────────────────────────────────
inline void DrawSlider(const D2D1_RECT_F& hit, int value, int id, int minValue) {
    const float cx0 = hit.left, cx1 = hit.right;
    const float cy = (hit.top + hit.bottom) * 0.5f;
    const float range = static_cast<float>(std::max(1, 100 - minValue));
    const float frac = std::clamp((value - minValue) / range, 0.0f, 1.0f);
    const float trackHalf = P(2.0f);
    const D2D1_RECT_F track = D2D1::RectF(cx0, cy - trackHalf, cx1, cy + trackHalf);
    FillRRect(track, trackHalf, C(kColFieldBorder));
    if (frac > 0.0f) {
        FillRRect(D2D1::RectF(cx0, cy - trackHalf, cx0 + (cx1 - cx0) * frac, cy + trackHalf), trackHalf, AccentColor());
    }
    const float knobX = cx0 + (cx1 - cx0) * frac;
    const bool hot = (g_hot == id) || (g_activeSlider == id);
    const float r = P(hot ? 9.5f : 8.5f);
    DrawCircle(knobX, cy, r, AccentColor());
    DrawCircle(knobX, cy, P(3.2f), C(kColBg));
    if (g_activeSlider == id || g_hot == id) StrokeCircle(knobX, cy, r + P(3.5f), C(kAccents[g_accentIndex].rgb, 0.25f), P(1.5f));
}

inline void DrawSelectorField(const D2D1_RECT_F& field, const std::wstring& value, bool open, bool hot) {
    const bool active = open || hot;
    FillRRect(field, P(9.0f), active ? C(kColFieldHover) : C(kColField));
    StrokeRRect(field, P(9.0f), active ? AccentColor() : C(kColFieldBorder), std::max(1.0f, P(active ? 1.4f : 1.0f)));
    DrawTxt(value, g_fmtBoldCenter.Get(),
            D2D1::RectF(field.left + P(12), field.top, field.right - P(30), field.bottom), C(kColText));
    const float cx = field.right - P(18.0f);
    const float cy = (field.top + field.bottom) * 0.5f;
    DrawChevron(cx, cy, P(4.5f), open, !open, active ? AccentColor() : C(kColMuted), std::max(1.5f, P(1.8f)));
}

// Option list drawn on top of the window while a selector is open.
inline void DrawDropdownList() {
    D2D1_RECT_F list;
    if (!DropdownListRect(&list)) return;
    const int count = DropdownCount();
    const NamedOption* opts = DropdownOptions();
    const bool dynamicMonitors = (g_dropOpen == DropKind::MonitorChoice);
    const bool genericChoice = (g_dropOpen == DropKind::GenericChoice);
    if ((!opts && !dynamicMonitors && !genericChoice) || count <= 0) return;
    const float pad = P(4.0f), itemH = P(30.0f);
    const D2D1_RECT_F shadow = D2D1::RectF(list.left, list.top + P(4.0f), list.right, list.bottom + P(4.0f));
    FillRRect(shadow, P(10.0f), C(0x000000, g_lightTheme ? 0.22f : 0.45f));
    FillRRect(list, P(10.0f), C(kColPopup));
    StrokeRRect(list, P(10.0f), C(kColFieldBorder), std::max(1.0f, P(1.0f)));
    const int current = DropdownSelected();
    const D2D1_COLOR_F accent = AccentColor();
    // Pass 1: item backgrounds.
    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F item = D2D1::RectF(list.left + pad, list.top + pad + i * itemH,
                                             list.right - pad, list.top + pad + (i + 1) * itemH);
        const bool disabledOption = (g_dropOpen == DropKind::IslandShape) && ShapeDisabled(i);
        const bool selected = (i == current);
        const bool hot = (g_hot == ID_DROPDOWN_ITEM_BASE + i);
        if (hot && !disabledOption) FillRRect(item, P(7.0f), C(kColFieldHover));
        else if (selected && !disabledOption) FillRRect(item, P(7.0f), C(kAccents[g_accentIndex].rgb, 0.15f));
    }
    // Pass 2: labels and the current-choice check mark. Kept separate from the
    // backgrounds so every label (including the first row, adjacent to the
    // dropdown shadow) is always painted on top of all item fills.
    for (int i = 0; i < count; ++i) {
        const D2D1_RECT_F item = D2D1::RectF(list.left + pad, list.top + pad + i * itemH,
                                             list.right - pad, list.top + pad + (i + 1) * itemH);
        const bool disabledOption = (g_dropOpen == DropKind::IslandShape) && ShapeDisabled(i);
        const bool selected = (i == current);
        std::wstring optionText;
        if (dynamicMonitors) optionText = g_monitorOptions[static_cast<size_t>(i)].label;
        else if (genericChoice) optionText = g_dropChoiceRow.optionLabels[static_cast<size_t>(i)];
        else optionText = opts[i].label;
        DrawTxt(optionText, g_fmtBodyMid.Get(),
                D2D1::RectF(item.left + P(12.0f), item.top, item.right - P(30.0f), item.bottom),
                disabledOption ? C(kColMuted, 0.45f) : (selected ? accent : C(kColText)));
        if (selected && !disabledOption) {
            const float cx = item.right - P(18.0f), cy = (item.top + item.bottom) * 0.5f;
            const float sw = std::max(1.6f, P(2.0f));
            DrawLineC({cx - P(4.5f), cy + P(0.3f)}, {cx - P(1.2f), cy + P(3.6f)}, accent, sw);
            DrawLineC({cx - P(1.2f), cy + P(3.6f)}, {cx + P(5.2f), cy - P(3.6f)}, accent, sw);
        }
    }
}

inline void DrawPageTabs(const D2D1_COLOR_F& accent) {
    static const wchar_t* kLabels[kPageCount] = {
        L"Основное", L"Сцены", L"Watch", L"Volume", L"System Monitor",
        L"Bluetooth", L"Calendar / Weather", L"DeskTimer", L"Files", L"Clipboard",
        L"Обновления"
    };
    for (int i = 0; i < kPageCount; ++i) {
        const D2D1_RECT_F& r = g_pageTabs[i];
        const bool active = (i == g_page);
        const bool hot = (g_hot == PageTabId(i));
        D2D1_COLOR_F fill = active ? accent : C(hot ? kColFieldHover : kColField);
        FillRRect(r, P(9.0f), fill);
        if (!active) StrokeRRect(r, P(9.0f), hot ? accent : C(kColFieldBorder), std::max(1.0f, P(1.0f)));
        DrawTxt(kLabels[i], g_fmtSmallBoldCenter.Get(),
                D2D1::RectF(r.left, r.top, r.right, r.bottom), active ? AccentInk() : C(hot ? kColText : kColMuted));
    }
}

inline void DrawGenericPage(const D2D1_COLOR_F& accent) {
    for (int i = 0; i < static_cast<int>(g_pageRows.size()); ++i) {
        const PageRow& r = g_pageRows[static_cast<size_t>(i)];
        if (r.type == PageRowType::Info) {
            // Info notes: muted text, up to two lines split at '\n'.
            std::wstring first = r.label, second;
            const size_t nl = r.label.find(L'\n');
            if (nl != std::wstring::npos) {
                first = r.label.substr(0, nl);
                second = r.label.substr(nl + 1);
            }
            const float lineH = P(19.0f);
            const float totalH = second.empty() ? lineH : lineH * 2.0f;
            const float top = (r.rect.top + r.rect.bottom) * 0.5f - totalH * 0.5f;
            DrawTxt(first, g_fmtSmallMid.Get(),
                    D2D1::RectF(r.rect.left + P(12.0f), top, r.rect.right - P(12.0f), top + lineH), C(kColMuted));
            if (!second.empty()) {
                DrawTxt(second, g_fmtSmallMid.Get(),
                        D2D1::RectF(r.rect.left + P(12.0f), top + lineH, r.rect.right - P(12.0f), top + lineH * 2.0f), C(kColMuted));
            }
            continue;
        }
        const bool sectionHot = g_hot == GenericRowId(i, 0);
        FillRRect(r.rect, P(10.0f), C(kColCard));
        StrokeRRect(r.rect, P(10.0f), sectionHot ? C(kColFieldBorder) : C(kColCardBorder), std::max(1.0f, P(1.0f)));
        if (r.type == PageRowType::BatteryAlerts) {
            const D2D1_RECT_F& hr = g_batteryAlertsHeaderRect;
            DrawTxt(r.label, g_fmtBodyMid.Get(),
                    D2D1::RectF(hr.left + P(16.0f), hr.top, hr.right - P(44.0f), hr.bottom), C(kColText));
            const bool chevronHot = sectionHot || g_batteryAlertsPinned;
            DrawChevron(hr.right - P(24.0f), (hr.top + hr.bottom) * 0.5f, P(4.5f), r.expanded, !r.expanded,
                        chevronHot ? accent : C(kColMuted), std::max(1.4f, P(1.7f)));
            if (r.expanded) {
                auto drawSmallToggle = [&](const D2D1_RECT_F& box, const wchar_t* key, bool def,
                                           const wchar_t* label) {
                    const bool on = GetBool(key, def);
                    const float cy = (box.top + box.bottom) * 0.5f;
                    const float cs = P(18.0f);
                    const D2D1_RECT_F cb = D2D1::RectF(box.left, cy - cs * 0.5f, box.left + cs, cy + cs * 0.5f);
                    DrawCheckbox(on, true, cb, accent);
                    DrawTxt(label, g_fmtSmallMid.Get(),
                            D2D1::RectF(box.left + P(26.0f), box.top, box.right, box.bottom), C(kColText));
                };
                drawSmallToggle(r.lowToggleRect, L"Modules.BatteryNotifyLow", true,
                                L"Уведомлять о низком заряде");
                drawSmallToggle(r.critToggleRect, L"Modules.BatteryNotifyCritical", true,
                                L"Критический заряд");
                drawSmallToggle(r.connectToggleRect, L"Modules.BatteryNotifyChargerConnect", false,
                                L"При подключении зарядного устройства");
                drawSmallToggle(r.disconnectToggleRect, L"Modules.BatteryNotifyChargerDisconnect", false,
                                L"При отключении зарядного устройства");
                auto drawStepper = [&](const D2D1_RECT_F& minusRect, const D2D1_RECT_F& plusRect,
                                       int minusSub, int plusSub, int value) {
                    const bool mh = g_hot == GenericRowId(i, minusSub);
                    const bool ph = g_hot == GenericRowId(i, plusSub);
                    FillRRect(minusRect, P(6.0f), C(mh ? kColFieldHover : kColField));
                    StrokeRRect(minusRect, P(6.0f), mh ? accent : C(kColFieldBorder),
                                std::max(1.0f, P(1.0f)));
                    FillRRect(plusRect, P(6.0f), C(ph ? kColFieldHover : kColField));
                    StrokeRRect(plusRect, P(6.0f), ph ? accent : C(kColFieldBorder),
                                std::max(1.0f, P(1.0f)));
                    DrawTxt(L"−", g_fmtSmallBoldCenter.Get(), minusRect, mh ? accent : C(kColText));
                    DrawTxt(L"+", g_fmtSmallBoldCenter.Get(), plusRect, ph ? accent : C(kColText));
                    DrawTxt(std::to_wstring(value) + L"%", g_fmtSmallBoldCenter.Get(),
                            D2D1::RectF(minusRect.right, minusRect.top, plusRect.left, plusRect.bottom), accent);
                };
                const int low = BatteryCore::ClampLowThreshold(
                    GetInt(L"Modules.BatteryLowPercent", BatteryCore::kLowThresholdDefault));
                const int crit = BatteryCore::ClampCriticalThreshold(
                    low, GetInt(L"Modules.BatteryCriticalPercent", BatteryCore::kCriticalThresholdDefault));
                drawStepper(r.lowMinusRect, r.lowPlusRect, 2, 3, low);
                drawStepper(r.critMinusRect, r.critPlusRect, 5, 6, crit);
                DrawTxt(L"Низкий заряд: 5–50% (по умолчанию 20%). Критический — ниже низкого. Уведомление — раз за цикл; повтор после зарядки выше порога на 5% или нового цикла.",
                        g_fmtSmallMid.Get(),
                        D2D1::RectF(r.rect.left + P(16.0f),
                                    r.rect.top + P(kBatteryAlertsHeaderH + 74.0f),
                                    r.rect.right - P(16.0f),
                                    r.rect.top + P(kBatteryAlertsExpandedH)),
                        C(kColMuted));
            }
            continue;
        }
        const float labelRight = r.rect.left + P(410.0f);
        if (r.type != PageRowType::Button) {
            DrawTxt(r.label, g_fmtBodyMid.Get(),
                    D2D1::RectF(r.rect.left + P(16.0f), r.rect.top, labelRight, r.rect.bottom), C(kColText));
        }

        if (r.type == PageRowType::Toggle) {
            DrawCheckbox(r.checked, true, r.cbRect, accent);
        } else if (r.type == PageRowType::Choice) {
            const D2D1_RECT_F box = r.choiceRect;
            const bool open = g_dropOpen == DropKind::GenericChoice && g_dropChoiceRow.key == r.key;
            const bool hot = sectionHot || open;
            FillRRect(box, P(8.0f), C(hot ? kColFieldHover : kColField));
            StrokeRRect(box, P(8.0f), hot ? accent : C(kColFieldBorder), std::max(1.0f, P(hot ? 1.4f : 1.0f)));
            DrawTxt(r.value, g_fmtBodyMid.Get(),
                    D2D1::RectF(box.left + P(12.0f), box.top, box.right - P(26.0f), box.bottom), C(kColText));
            DrawChevron(box.right - P(16.0f), (box.top + box.bottom) * 0.5f, P(4.0f), false, true,
                        hot ? accent : C(kColMuted), std::max(1.4f, P(1.7f)));
        } else if (r.type == PageRowType::Number) {
            const bool plusHot = g_hot == GenericRowId(i, 2);
            const bool minusHot = g_hot == GenericRowId(i, 1);
            FillRRect(r.minusRect, P(8.0f), C(minusHot ? kColFieldHover : kColField));
            StrokeRRect(r.minusRect, P(8.0f), minusHot ? accent : C(kColFieldBorder), std::max(1.0f, P(1.0f)));
            FillRRect(r.plusRect, P(8.0f), C(plusHot ? kColFieldHover : kColField));
            StrokeRRect(r.plusRect, P(8.0f), plusHot ? accent : C(kColFieldBorder), std::max(1.0f, P(1.0f)));
            DrawTxt(L"−", g_fmtBoldCenter.Get(), r.minusRect, minusHot ? accent : C(kColText));
            DrawTxt(L"+", g_fmtBoldCenter.Get(), r.plusRect, plusHot ? accent : C(kColText));
            DrawTxt(r.value, g_fmtBoldRight.Get(),
                    D2D1::RectF(r.minusRect.left - P(130.0f), r.rect.top, r.minusRect.left - P(8.0f), r.rect.bottom), accent);
        } else if (r.type == PageRowType::Button) {
            const D2D1_RECT_F btn = D2D1::RectF(r.rect.right - P(250.0f), r.rect.top + P(3.0f), r.rect.right - P(12.0f), r.rect.bottom - P(3.0f));
            D2D1_COLOR_F fill = r.danger ? C(kColDanger) : accent;
            if (sectionHot) fill = D2D1::ColorF(std::min(1.0f, fill.r + .10f), std::min(1.0f, fill.g + .10f), std::min(1.0f, fill.b + .10f), 1.0f);
            FillRRect(btn, P(9.0f), fill);
            DrawTxt(r.label, g_fmtBoldCenter.Get(), btn, r.danger ? C(0xFFFFFF) : AccentInk());
        } else if (r.type == PageRowType::Edit) {
            FillRRect(r.editRect, P(8.0f), C(kColField));
            StrokeRRect(r.editRect, P(8.0f), C(kColFieldBorder), std::max(1.0f, P(1.0f)));
        }
    }
}

inline void DrawCard(const D2D1_RECT_F& r) {
    FillRRect(r, P(14.0f), C(kColCard));
    StrokeRRect(r, P(14.0f), C(kColCardBorder), std::max(1.0f, P(1.0f)));
}

inline void Paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    if (!g_d2d || !g_dw) { EndPaint(hwnd, &ps); return; }

    RECT cr{};
    GetClientRect(hwnd, &cr);
    const UINT cw = static_cast<UINT>(std::max<LONG>(1, cr.right - cr.left));
    const UINT ch = static_cast<UINT>(std::max<LONG>(1, cr.bottom - cr.top));
    g_clientH = static_cast<int>(ch);
    g_clientW = static_cast<int>(cw);
    if (!g_rt) {
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
            96.0f, 96.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
        g_d2d->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(cw, ch)), &g_rt);
        g_brush.Reset();
    } else {
        D2D1_SIZE_U cur = g_rt->GetPixelSize();
        if (cur.width != cw || cur.height != ch) g_rt->Resize(D2D1::SizeU(cw, ch));
    }
    if (!g_rt) { EndPaint(hwnd, &ps); return; }

    const UINT dpi = GetDpiForWindow(hwnd);
    g_scale = dpi > 0 ? dpi / 96.0f : 1.0f;
    UpdatePalette();
    ComputeLayout();
    ComputeLayoutForRowGeometryOnly();
    BuildPageRows();
    UpdateEditGeometry(hwnd);
    EnsureFormats();

    g_rt->BeginDraw();
    g_rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g_rt->Clear(C(kColBg));

    const D2D1_COLOR_F accent = AccentColor();
    const float W = static_cast<float>(cw), H = static_cast<float>(ch);

    // Accent outline around the whole window (plus the DWM border colour).
    {
        const D2D1_RECT_F edge = D2D1::RectF(P(1.5f), P(1.5f), W - P(1.5f), H - P(1.5f));
        StrokeRRect(edge, P(8.0f), accent, P(2.0f));
    }

    // Header
    DrawTxt(L"DeskPulse", g_fmtTitle.Get(), Rc(24, 12, 188, 44), C(kColText));
    DrawTxt(L"Настройки", g_fmtSmall.Get(), Rc(24, 46, 188, 66), C(kColMuted));
    DrawPageTabs(accent);

    if (g_page == 0) {
    g_rt->PushAxisAlignedClip(D2D1::RectF(0.0f, P(kContentTopDip), W, H - P(kFooterReserveDip)), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // ── 1. Оформление ────────────────────────────────────────────────────────
    DrawCard(g_rcCardAppearance);
    {
        const float lx = 42.0f;
        DrawTxt(L"Оформление", g_fmtH2.Get(), MainRc(lx, 94, 530, 116), C(kColText));
        DrawTxt(L"Фон", g_fmtBodyMid.Get(), MainRc(lx, 122, 326, 154), C(kColMuted));
        DrawSelectorField(g_rcBackdrop, kBackdrops[g_backdropIndex].label,
                          g_dropOpen == DropKind::Backdrop, g_hot == ID_BACKDROP_FIELD);
        DrawTxt(L"Тема", g_fmtBodyMid.Get(), MainRc(lx, 160, 326, 192), C(kColMuted));
        DrawSelectorField(g_rcTheme, kBaseThemes[g_themeIndex].label,
                          g_dropOpen == DropKind::Theme, g_hot == ID_THEME_FIELD);
        DrawTxt(L"Цвет", g_fmtBodyMid.Get(), MainRc(lx, 198, 326, 222), C(kColMuted));

        for (int i = 0; i < kAccentCount; ++i) {
            const float cx = (g_swatches[i].left + g_swatches[i].right) * 0.5f;
            const float cy = (g_swatches[i].top + g_swatches[i].bottom) * 0.5f;
            const bool selected = (i == g_accentIndex);
            const bool hot = (g_hot == ID_SWATCH_BASE + i);
            if (selected) StrokeCircle(cx, cy, P(9.5f), C(kAccents[i].rgb), std::max(1.5f, P(1.8f)));
            else if (hot) StrokeCircle(cx, cy, P(9.5f), C(kAccents[i].rgb, 0.55f), std::max(1.2f, P(1.4f)));
            DrawCircle(cx, cy, hot || selected ? P(7.2f) : P(6.6f), C(kAccents[i].rgb));
            if (selected) {
                const D2D1_COLOR_F ink = AccentInk();
                DrawLineC({cx - P(3.0f), cy + P(0.2f)}, {cx - P(0.8f), cy + P(2.4f)}, ink, std::max(1.3f, P(1.7f)));
                DrawLineC({cx - P(0.8f), cy + P(2.4f)}, {cx + P(3.4f), cy - P(2.4f)}, ink, std::max(1.3f, P(1.7f)));
            }
        }

        DrawTxt(L"Прозрачность", g_fmtBodyMid.Get(), MainRc(lx, 246, 330, 268), C(kColMuted));
        DrawTxt(std::to_wstring(g_opacity) + L"%", g_fmtBoldRight.Get(), MainRc(424, 246, 530, 268), accent);
        DrawSlider(g_rcOpacity, g_opacity, ID_OPACITY, 40);
    }

    // ── 2. Стиль острова ────────────────────────────────────────────────────
    DrawCard(g_rcCardStyle);
    {
        DrawTxt(L"Стиль острова", g_fmtH2.Get(), MainRc(42, 336, 530, 358), C(kColText));
        DrawSelectorField(g_rcIslandShape, kShapeOptions[EffectiveShapeIndex()].label,
                          g_dropOpen == DropKind::IslandShape, g_hot == ID_ISLAND_SHAPE_FIELD);
        DrawTxt(L"Форма острова не зависит от цветовой темы.", g_fmtSmallMid.Get(),
                MainRc(42, 412, 530, 434), C(kColMuted));
    }

    // ── 4. Система ──────────────────────────────────────────────────────────
    DrawCard(g_rcCardSystem);
    {
        const float lx = 42.0f;
        DrawTxt(L"Система", g_fmtH2.Get(), MainRc(lx, 482, 530, 504), C(kColText));
        DrawTxt(L"Громкость системы", g_fmtBodyMid.Get(), MainRc(lx, 512, 360, 534), C(kColMuted));
        DrawTxt(std::to_wstring(g_volume) + L"%", g_fmtBoldRight.Get(), MainRc(424, 512, 530, 534), accent);
        DrawSlider(g_rcVolume, g_volume, ID_VOLUME, 0);

        if (g_hot == ID_TOPMOST) FillRRect(g_rcTopmost, P(8.0f), C(kColField, 0.45f));
        DrawCheckbox(g_topmost, true, D2D1::RectF(g_rcTopmost.left + P(8), g_rcTopmost.top + P(5), g_rcTopmost.left + P(28), g_rcTopmost.top + P(25)), accent);
        DrawTxt(L"Поверх всех окон", g_fmtBodyMid.Get(), MainRc(72, 574, 530, 604), C(kColText));

        if (g_hot == ID_AUTOSTART) FillRRect(g_rcAutostart, P(8.0f), C(kColField, 0.45f));
        DrawCheckbox(g_autostart, true, D2D1::RectF(g_rcAutostart.left + P(8), g_rcAutostart.top + P(5), g_rcAutostart.left + P(28), g_rcAutostart.top + P(25)), accent);
        DrawTxt(L"Запускать с Windows", g_fmtBodyMid.Get(), MainRc(72, 606, 530, 636), C(kColText));
    }

    // ── 6. Информация о программе ───────────────────────────────────────────
    DrawCard(g_rcCardInfo);
    {
        DrawTxt(L"Информация о программе", g_fmtH2.Get(), MainRc(42, 676, 530, 698), C(kColText));
        DrawTxt(std::wstring(L"DeskPulse ") + DESKPULSE_RELEASE_NAME, g_fmtBold.Get(), MainRc(42, 706, 530, 728), C(kColText));
        DrawTxt(std::wstring(L"Версия ") + DESKPULSE_VERSION_STRING, g_fmtSmall.Get(), MainRc(42, 730, 530, 750), C(kColMuted));
    }

    // ── 3. Сцены и порядок ──────────────────────────────────────────────────
    DrawCard(g_rcCardTabs);
    {
        DrawTxt(L"Сцены и порядок", g_fmtH2.Get(), MainRc(582, 94, 1076, 116), C(kColText));
        DrawTxt(L"Watch закреплена первой · остальные — перетаскиванием или стрелками", g_fmtSmallMid.Get(), MainRc(582, 118, 1086, 138), C(kColSubtle));
        DrawTxt(L"Включение и отключение сцен — на вкладке «Сцены»", g_fmtSmallMid.Get(), MainRc(582, 140, 1086, 160), C(kColMuted));

        FillRectC(MainRc(582, 188, 1086, 189), C(kColCardBorder));

        const bool dragging = g_dragRow >= 0 && g_dragMoved;
        for (int i = 0; i < g_visibleRowCount; ++i) {
            const RowUi& row = g_rows[i];
            const TabRowDef* def = FindRowDef(row.kind);
            if (!def) continue;
            const bool isDragged = dragging && i == g_dragRow;
            const bool isHotRow = g_hot == RowId(i, 0);
            if (isDragged) {
                FillRRect(row.row, P(10.0f), C(kAccents[g_accentIndex].rgb, 0.16f));
                StrokeRRect(row.row, P(10.0f), C(kAccents[g_accentIndex].rgb, 0.55f), std::max(1.0f, P(1.0f)));
            } else if (isHotRow) {
                FillRRect(row.row, P(10.0f), C(kColField, 0.75f));
            }

            const float cy = (row.row.top + row.row.bottom) * 0.5f;
            const D2D1_RECT_F lr = D2D1::RectF(row.row.left + P(16), row.row.top, row.up.left - P(8), row.row.bottom);
            const bool pinnedFirst = IsPinnedSceneKind(row.kind);
            const std::wstring rowLabel = pinnedFirst
                ? std::wstring(def->label) + L"  ·  закреплена первой"
                : std::wstring(def->label);
            DrawTxt(rowLabel, g_fmtBodyMid.Get(), lr, C(kColText));

            const bool upEnabled = i > 0 && !pinnedFirst;
            const bool downEnabled = i + 1 < g_visibleRowCount && !pinnedFirst;
            const bool upHot = upEnabled && g_hot == RowId(i, 2);
            const bool downHot = downEnabled && g_hot == RowId(i, 3);
            if (upHot) FillRRect(row.up, P(7.0f), C(kColFieldHover));
            if (downHot) FillRRect(row.down, P(7.0f), C(kColFieldHover));
            if (upEnabled) FillRRect(row.up, P(7.0f), C(kColField, upHot ? 1.0f : 0.7f));
            if (downEnabled) FillRRect(row.down, P(7.0f), C(kColField, downHot ? 1.0f : 0.7f));
            const float ux = (row.up.left + row.up.right) * 0.5f;
            const float dx = (row.down.left + row.down.right) * 0.5f;
            DrawChevron(ux, cy, P(4.5f), true, false, upEnabled ? (upHot ? accent : C(kColMuted)) : C(kColSubtle, 0.5f), std::max(1.5f, P(1.8f)));
            DrawChevron(dx, cy, P(4.5f), false, true, downEnabled ? (downHot ? accent : C(kColMuted)) : C(kColSubtle, 0.5f), std::max(1.5f, P(1.8f)));

            if (i + 1 < g_visibleRowCount) {
                FillRectC(D2D1::RectF(row.row.left + P(10), row.row.bottom - std::max(1.0f, P(1.0f)), row.row.right - P(10), row.row.bottom), C(kColCardBorder, 0.55f));
            }
        }
        if (g_visibleRowCount == 0) {
            DrawTxt(L"Нет включённых сцен — включите их на вкладке «Сцены»", g_fmtSmallMid.Get(), MainRc(582, 204, 1076, 228), C(kColMuted));
        }

        const bool resetHot = g_hot == ID_RESET;
        FillRRect(g_rcReset, P(9.0f), C(resetHot ? kColFieldHover : kColField));
        StrokeRRect(g_rcReset, P(9.0f), resetHot ? accent : C(kColFieldBorder), std::max(1.0f, P(1.0f)));
        DrawTxt(L"Сбросить порядок", g_fmtSmallBoldCenter.Get(),
                D2D1::RectF(g_rcReset.left, g_rcReset.top, g_rcReset.right, g_rcReset.bottom),
                resetHot ? accent : C(kColMuted));
    }

    // ── 5. Настройки острова ────────────────────────────────────────────────
    DrawCard(g_rcCardIsland);
    {
        const float lx = 582.0f;
        DrawTxt(L"Настройки острова", g_fmtH2.Get(), MainRc(lx, 606, 1076, 628), C(kColText));

        DrawTxt(L"Режим отображения", g_fmtBodyMid.Get(), MainRc(lx, 634, 806, 666), C(kColMuted));
        DrawSelectorField(g_rcIslandMode, EffectiveStripMode() ? L"Полоска" : L"Остров",
                          g_dropOpen == DropKind::IslandMode, g_hot == ID_ISLAND_MODE_FIELD);

        DrawTxt(L"Положение острова", g_fmtBodyMid.Get(), MainRc(lx, 674, 806, 706), C(kColMuted));
        const std::wstring currentPos = GetStr(L"Appearance.Position", L"top-center");
        std::wstring currentPosLabel = kIslandPositions[0].label;
        for (int i = 0; i < kIslandPositionCount; ++i) {
            if (_wcsicmp(kIslandPositions[i].id, currentPos.c_str()) == 0) {
                currentPosLabel = kIslandPositions[i].label;
                break;
            }
        }
        DrawSelectorField(g_rcIslandPosition, currentPosLabel,
                          g_dropOpen == DropKind::IslandPosition, g_hot == ID_ISLAND_POS_FIELD);

        // Global display mode: all monitors (default) or one selected monitor.
        RefreshMonitorOptions();
        const bool monitorSingle = MonitorSingleMode();
        DrawTxt(L"Отображать на", g_fmtBodyMid.Get(), MainRc(lx, 714, 806, 746), C(kColMuted));
        DrawSelectorField(g_rcMonitorMode, monitorSingle ? L"Одном мониторе" : L"Всех мониторах",
                          g_dropOpen == DropKind::MonitorMode, g_hot == ID_MONITOR_MODE_FIELD);
        if (monitorSingle) {
            DrawTxt(L"Монитор", g_fmtBodyMid.Get(), MainRc(lx, 754, 806, 786), C(kColMuted));
            DrawSelectorField(g_rcMonitorChoice, EffectiveMonitorLabel(),
                              g_dropOpen == DropKind::MonitorChoice, g_hot == ID_MONITOR_CHOICE_FIELD);
            if (g_monitorFallbackActive) {
                DrawTxt(L"Выбранный монитор недоступен — временно используется основной",
                        g_fmtSmall.Get(), MainRc(lx, 786, 1086, 802), C(kColDanger));
            }
        }

        auto drawOffsetRow = [&](float y, const wchar_t* labelText, int value,
                                 const D2D1_RECT_F& minusRect, const D2D1_RECT_F& plusRect,
                                 int minusId, int plusId) {
            DrawTxt(labelText, g_fmtBodyMid.Get(), MainRc(lx, y, 872, y + 34), C(kColMuted));
            const bool minusHot = g_hot == minusId;
            const bool plusHot = g_hot == plusId;
            FillRRect(minusRect, P(8.0f), C(minusHot ? kColFieldHover : kColField));
            StrokeRRect(minusRect, P(8.0f), minusHot ? accent : C(kColFieldBorder), std::max(1.0f, P(1.0f)));
            FillRRect(plusRect, P(8.0f), C(plusHot ? kColFieldHover : kColField));
            StrokeRRect(plusRect, P(8.0f), plusHot ? accent : C(kColFieldBorder), std::max(1.0f, P(1.0f)));
            DrawTxt(L"−", g_fmtBoldCenter.Get(), minusRect, minusHot ? accent : C(kColText));
            DrawTxt(L"+", g_fmtBoldCenter.Get(), plusRect, plusHot ? accent : C(kColText));
            DrawTxt(std::to_wstring(value), g_fmtBoldRight.Get(), MainRc(880, y, 982, y + 34), accent);
        };
        drawOffsetRow(806.0f, L"Отступ по горизонтали",
                      std::clamp(GetInt(L"Appearance.OffsetX", 0), -600, 600),
                      g_rcOffsetXMinus, g_rcOffsetXPlus, ID_OFFSET_X_MINUS, ID_OFFSET_X_PLUS);
        drawOffsetRow(846.0f, L"Отступ от края по вертикали",
                      std::clamp(GetInt(L"Appearance.OffsetY", 0), -200, 400),
                      g_rcOffsetYMinus, g_rcOffsetYPlus, ID_OFFSET_Y_MINUS, ID_OFFSET_Y_PLUS);

        DrawTxt(L"Режим, монитор и положение применяются сразу.",
                g_fmtSmall.Get(), MainRc(lx, 892, 1086, 908), C(kColSubtle));
        DrawTxt(L"Сохранение — кнопкой «Сохранить».",
                g_fmtSmall.Get(), MainRc(lx, 908, 1086, 924), C(kColSubtle));
        DrawTxt(L"X — сдвиг вправо/влево, Y — отступ сверху или снизу.",
                g_fmtSmall.Get(), MainRc(lx, 924, 1086, 940), C(kColSubtle));
    }
    g_rt->PopAxisAlignedClip();

    // Vertical scrollbar when the window is shorter than the full content.
    if (g_scrollMax > 0.0f) {
        const float trackX = W - P(10.0f);
        const float vpTop = P(kContentTopDip) + P(6.0f);
        const float vpBottom = H - P(kFooterReserveDip) - P(6.0f);
        const float trackH = std::max(P(20.0f), vpBottom - vpTop);
        FillRRect(D2D1::RectF(trackX, vpTop, trackX + P(4.0f), vpTop + trackH), P(2.0f), C(kColFieldBorder, 0.55f));
        const float visibleH = std::max(1.0f, H - P(kFooterReserveDip) - P(kContentTopDip));
        const float contentH = std::max(1.0f, (kMainContentBottomDip - kContentTopDip) * g_scale);
        const float thumbH = std::clamp(trackH * (visibleH / contentH), P(30.0f), trackH);
        const float travel = std::max(1.0f, trackH - thumbH);
        const float t = std::clamp(g_scrollY / g_scrollMax, 0.0f, 1.0f);
        const float y0 = vpTop + travel * t;
        FillRRect(D2D1::RectF(trackX, y0, trackX + P(4.0f), y0 + thumbH), P(2.0f), C(kColMuted, 0.85f));
    }

    } else {
        DrawGenericPage(accent);
    }

    // ── Footer ──────────────────────────────────────────────────────────────
    const float hDip = g_scale > 0.0f ? H / g_scale : 944.0f;
    DrawTxt(L"Разработчик: DeskHunt", g_fmtSmallMid.Get(), Rc(24, hDip - 46, 400, hDip - 14), C(kColSubtle));

    {
        // Status: unsaved hint or the "saved" flash.
        std::wstring status;
        D2D1_COLOR_F statusColor = C(kColMuted);
        const ULONGLONG now = GetTickCount64();
        if (now < g_savedFlashUntil) {
            status = L"Сохранено";
            statusColor = accent;
        } else if (g_dirty) {
            status = L"Есть несохранённые изменения";
            statusColor = C(kColMuted);
        }
        if (!status.empty()) {
            DrawTxt(status, g_fmtSmallRight.Get(), Rc(400, hDip - 44, 596, hDip - 16), statusColor);
        }
    }

    const bool closeHot = g_hot == ID_CLOSE;
    FillRRect(g_rcClose, P(10.0f), C(closeHot ? kColFieldHover : kColField));
    StrokeRRect(g_rcClose, P(10.0f), C(kColFieldBorder), std::max(1.0f, P(1.0f)));
    DrawTxt(L"Закрыть", g_fmtBoldCenter.Get(), D2D1::RectF(g_rcClose.left, g_rcClose.top, g_rcClose.right, g_rcClose.bottom),
            C(closeHot ? kColText : kColMuted));

    const bool saveHot = g_hot == ID_SAVE;
    D2D1_COLOR_F saveFill = accent;
    if (saveHot) saveFill = D2D1::ColorF(std::min(1.0f, accent.r + 0.10f), std::min(1.0f, accent.g + 0.10f), std::min(1.0f, accent.b + 0.10f), 1.0f);
    FillRRect(g_rcSave, P(10.0f), saveFill);
    DrawTxt(L"Сохранить", g_fmtBoldCenter.Get(), D2D1::RectF(g_rcSave.left, g_rcSave.top, g_rcSave.right, g_rcSave.bottom), AccentInk());

    // An open option list floats above every control and the footer.
    DrawDropdownList();

    const HRESULT hr = g_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        g_rt.Reset();
        g_brush.Reset();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    EndPaint(hwnd, &ps);
}

// ── window procedure ─────────────────────────────────────────────────────────
inline LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_SIZE:
            g_clientW = LOWORD(lParam);
            g_clientH = HIWORD(lParam);
            if (g_rt) {
                const UINT w = LOWORD(lParam), h = HIWORD(lParam);
                if (w > 0 && h > 0) g_rt->Resize(D2D1::SizeU(w, h));
            }
            if (g_edit) UpdateEditGeometry(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_MOUSEWHEEL:
            if (g_page == 0 && g_dropOpen == DropKind::None && g_scrollMax > 0.0f) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                g_scrollY = std::clamp(g_scrollY - (static_cast<float>(delta) / WHEEL_DELTA) * P(56.0f),
                                       0.0f, g_scrollMax);
                UpdateEditGeometry(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                             suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint(hwnd);
            return 0;
        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lParam) == g_edit || reinterpret_cast<HWND>(lParam) == g_edit2) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                SetTextColor(hdc, ToColorRef(kColText));
                SetBkColor(hdc, ToColorRef(kColField));
                if (!g_editBrush) RefreshEditBrush();
                if (g_editBrush) return reinterpret_cast<LRESULT>(g_editBrush);
            }
            break;
        case WM_COMMAND:
            if (reinterpret_cast<HWND>(lParam) == g_edit) {
                const WORD code = HIWORD(wParam);
                if (code == EN_KILLFOCUS) {
                    ApplyCityFromEdit();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            } else if (reinterpret_cast<HWND>(lParam) == g_edit2) {
                if (HIWORD(wParam) == EN_KILLFOCUS) {
                    ApplyCityFromEdit();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            g_mouse = {x, y};
            if (!g_batteryAlertsMouseTracked) {
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) g_batteryAlertsMouseTracked = true;
            }
            if (g_page == PageSystemMonitor && !g_activeSlider && g_dragRow < 0) {
                // Hover-expand only while the cursor stays within the whole
                // block (header + expanded body). Moving from the header into
                // the body keeps it open; leaving the area collapses it unless
                // the header was clicked to pin it.
                BuildPageRows();
                const bool wasOpen = g_batteryAlertsHoverOpen;
                const bool inHeader = InRect(g_batteryAlertsHeaderRect, x, y);
                const bool inRegion = InRect(g_batteryAlertsRegionRect, x, y);
                if (inHeader || (wasOpen && inRegion)) {
                    g_batteryAlertsHoverOpen = true;
                } else if (!g_batteryAlertsPinned) {
                    g_batteryAlertsHoverOpen = false;
                }
                if (g_batteryAlertsHoverOpen != wasOpen) {
                    BuildPageRows();
                    if (g_hot != 0) g_hot = 0;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            if (g_activeSlider) {
                UpdateSliderFromX(g_activeSlider, x, false);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_dragRow >= 0) {
                if (!g_dragMoved) {
                    if (std::abs(x - g_dragStart.x) + std::abs(y - g_dragStart.y) > static_cast<int>(P(6.0f))) g_dragMoved = true;
                }
                if (g_dragMoved) {
                    int target = 0;
                    for (int i = 0; i < g_visibleRowCount; ++i) {
                        const float mid = (g_rows[i].row.top + g_rows[i].row.bottom) * 0.5f;
                        if (static_cast<float>(y) >= mid) target = i;
                    }
                    // Never drop above the pinned Watch row (when it is enabled).
                    if (g_visibleRowCount > 0 && IsPinnedSceneKind(g_rows[0].kind) && g_dragRow > 0 && target == 0) {
                        target = 1;
                    }
                    if (target != g_dragRow) {
                        MoveRow(g_dragRow, target);
                        g_dragRow = target;
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            const int hit = HitTest(x, y);
            if (hit != g_hot) {
                g_hot = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            g_batteryAlertsMouseTracked = false;
            g_batteryAlertsHoverOpen = false;
            if (g_page == PageSystemMonitor) BuildPageRows();
            if (g_hot != 0) g_hot = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(hwnd);
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            g_mouse = {x, y};
            const int hit = HitTest(x, y);
            g_hot = hit;
            HandleClick(hit, x, y);
            if (IsWindow(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONUP: {
            const int x = GET_X_LPARAM(lParam);
            if (g_activeSlider) {
                const int id = g_activeSlider;
                g_activeSlider = 0;
                ReleaseCapture();
                UpdateSliderFromX(id, x, true);
                if (IsWindow(hwnd)) InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_dragRow >= 0) {
                g_dragRow = -1;
                g_dragMoved = false;
                ReleaseCapture();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lParam) != hwnd) {
                g_activeSlider = 0;
                g_dragRow = -1;
                g_dragMoved = false;
            }
            return 0;
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                const int hit = HitTest(pt.x, pt.y);
                if (hit >= ID_ROW_BASE) {
                    const int row = (hit - ID_ROW_BASE) / 10;
                    const int sub = (hit - ID_ROW_BASE) % 10;
                    const bool draggable = sub == 0 && row >= 0 && row < g_visibleRowCount &&
                                           !IsPinnedSceneKind(g_rows[row].kind);
                    SetCursor(LoadCursorW(nullptr, draggable ? IDC_SIZEALL : IDC_HAND));
                } else if (hit != ID_NONE || (g_edit && GetFocus() == g_edit)) {
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                } else {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                }
                return TRUE;
            }
            break;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                if (g_dropOpen != DropKind::None) {
                    CloseDropdown();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
                CloseAndDiscard();
                return 0;
            }
            if (wParam == VK_RETURN) { SaveAll(); return 0; }
            break;
        case WM_TIMER:
            if (wParam == 1) {
                KillTimer(hwnd, 1);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case kUpdaterChangedMessage:
            // A background updater worker finished; refresh only if we are
            // still alive and on (or returning to) the Updates page.
            if (g_page == PageUpdates) BuildPageRows();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case kMonitorsChangedMessage:
            // Monitor hot-plug / topology changed: refresh from the cached list
            // without enumerating displays or recreating the window.
            RefreshMonitorOptions();
            ComputeLayout();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 1;
            mmi->ptMinTrackSize.y = 1;
            return 0;
        }
        case WM_COPYDATA: {
            const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lParam);
            if (!cds || cds->dwData != kSettingCopyDataMagic || !cds->lpData || cds->cbData < sizeof(wchar_t)) return 0;
            const wchar_t* data = static_cast<const wchar_t*>(cds->lpData);
            const size_t n = cds->cbData / sizeof(wchar_t);
            const size_t keyLen = wcsnlen(data, n);
            std::wstring key(data, keyLen);
            std::wstring value;
            if (keyLen + 1 < n) {
                const wchar_t* v = data + keyLen + 1;
                value.assign(v, wcsnlen(v, n - keyLen - 1));
            }
            ApplyExternalSetting(key, value);
            return 1;
        }
        case WM_CLOSE:
            CloseAndDiscard();
            return 0;
        case WM_DESTROY:
            if (g_dirty) DiscardChanges();
            if (g_editFont) { DeleteObject(g_editFont); g_editFont = nullptr; }
            if (g_editBrush) { DeleteObject(g_editBrush); g_editBrush = nullptr; }
            g_edit = nullptr;
            g_edit2 = nullptr;
            g_wnd = nullptr;
            g_rt.Reset();
            g_brush.Reset();
            g_d2d.Reset();
            g_dw.Reset();
            g_roundStroke.Reset();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ── open / close ─────────────────────────────────────────────────────────────
// Notifies the open Settings window that updater state changed (safe to call
// from any process/thread: only posts a message).
inline void NotifyUpdaterChanged() {
    HWND w = g_wnd;
    if (w && IsWindow(w)) PostMessageW(w, kUpdaterChangedMessage, 0, 0);
}
inline void NotifyMonitorsChanged() {
    HWND w = g_wnd;
    if (w && IsWindow(w)) PostMessageW(w, kMonitorsChangedMessage, 0, 0);
}

inline void Open(HWND owner, void (*applyFn)(), int initialPage = 0) {
    g_applyFn = applyFn;
    if (initialPage < 0 || initialPage >= kPageCount) initialPage = 0;
    if (g_wnd && IsWindow(g_wnd)) {
        // Single settings window: activate the existing window and switch to
        // the requested page; the unsaved draft/snapshot stay intact.
        SwitchPage(initialPage);
        ShowWindow(g_wnd, SW_RESTORE);
        SetForegroundWindow(g_wnd);
        SetFocus(g_wnd);
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }

    EnsureFactories();
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    const wchar_t* kClass = L"DeskPulse.Settings";
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kClass;
        wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
        if (!wc.hIcon) wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wc.hIconSm = wc.hIcon;
        RegisterClassExW(&wc);
        reg = true;
    }

    g_snapshot = SnapshotStore();
    g_dirty = false;
    g_savedFlashUntil = 0;
    g_hot = 0;
    g_activeSlider = 0;
    g_dragRow = -1;
    g_dropOpen = DropKind::None;
    g_page = initialPage;
    g_scrollY = 0.0f;
    g_scrollMax = 0.0f;
    g_clientH = 0;
    g_clientW = 0;

    UINT dpi = 96;
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using GetDpiForSystem_t = UINT(WINAPI*)();
        auto fn = reinterpret_cast<GetDpiForSystem_t>(GetProcAddress(user32, "GetDpiForSystem"));
        if (fn) dpi = fn();
    }
    const float sc = dpi / 96.0f;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_APPWINDOW;
    RECT wr = {0, 0, static_cast<LONG>(std::lround(1120 * sc)), static_cast<LONG>(std::lround(944 * sc))};
    AdjustWindowRectEx(&wr, style, FALSE, exStyle);
    int winW = wr.right - wr.left, winH = wr.bottom - wr.top;

    int px = CW_USEDEFAULT, py = CW_USEDEFAULT;
    HMONITOR mon = MonitorFromWindow(owner ? owner : GetDesktopWindow(), MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        const RECT& wa = mi.rcWork;
        const int workW = static_cast<int>(wa.right - wa.left);
        const int workH = static_cast<int>(wa.bottom - wa.top);
        if (winW > workW) winW = workW;
        if (winH > workH) winH = workH;
        px = wa.left + std::max(0, (workW - winW) / 2);
        py = wa.top + std::max(0, (workH - winH) / 2);
    }

    g_wnd = CreateWindowExW(exStyle, kClass, L"DeskPulse — Настройки", style, px, py, winW, winH,
                            owner, nullptr, inst, nullptr);
    if (!g_wnd) return;
    {
        RECT cr{};
        GetClientRect(g_wnd, &cr);
        g_clientH = cr.bottom;
        g_clientW = cr.right;
    }

    g_edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, g_wnd, nullptr, inst, nullptr);
    if (g_edit) {
        SendMessageW(g_edit, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SetWindowSubclass(g_edit, EditSubclassProc, 1, 0);
    }
    g_edit2 = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | WS_CLIPSIBLINGS, 0, 0, 10, 10, g_wnd, nullptr, inst, nullptr);
    if (g_edit2) {
        SendMessageW(g_edit2, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        SetWindowTextW(g_edit2, GetStr(L"Modules.ClipboardExcludedApps", L"").c_str());
        SetWindowSubclass(g_edit2, Edit2SubclassProc, 2, 0);
        ShowWindow(g_edit2, SW_HIDE);
    }

    g_scale = sc;
    ComputeLayout();
    ComputeLayoutForRowGeometryOnly();
    LoadUiFromStore();
    BuildPageRows();
    RefreshEditBrush();
    UpdateWindowChrome(g_wnd);
    UpdateEditGeometry(g_wnd);

    ShowWindow(g_wnd, SW_SHOW);
    SetForegroundWindow(g_wnd);
    SetFocus(g_wnd);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

} // namespace SettingsUI
