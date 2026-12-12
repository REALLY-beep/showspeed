// showspeed — real-time network speed on the Windows taskbar (left of the tray).
// Build: build.bat  (MSVC)
//
// The widget is a child window of the taskbar itself (Shell_TrayWnd), so it is
// shown exactly when the taskbar is shown: no z-order fights, no guessing about
// fullscreen apps. Layered child windows need the Windows 8+ manifest
// (showspeed.manifest), which build.bat embeds.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000000
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>
#include <cstdio>
#include <algorithm>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

using namespace Gdiplus;

static const wchar_t* kCtrlClass    = L"ShowSpeedController";
static const wchar_t* kOverlayClass = L"ShowSpeedOverlay";
static const wchar_t* kRunKey  = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunName = L"ShowSpeed";

enum { TIMER_SPEED = 1, TIMER_POS = 2 };
enum { CMD_AUTOSTART = 100, CMD_EXIT = 101 };

static HINSTANCE g_inst;
static HWND      g_ctrl;               // hidden top-level window: timers, menu, messages
static HWND      g_hwnd;               // the widget, child of the taskbar
static UINT      g_msgTaskbarCreated;  // sent when Explorer restarts
static ULONG64   g_lastIn, g_lastOut;
static ULONGLONG g_lastTick;
static double    g_down, g_up;         // bytes per second
static int       g_w = 0, g_h = 0;     // widget size in physical pixels

// ---------- network counters ----------
static bool ReadCounters(ULONG64& in, ULONG64& out) {
    PMIB_IF_TABLE2 t = nullptr;
    if (GetIfTable2(&t) != NO_ERROR) return false;
    in = out = 0;
    for (ULONG i = 0; i < t->NumEntries; ++i) {
        const MIB_IF_ROW2& r = t->Table[i];
        if (r.Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        if (r.OperStatus != IfOperStatusUp) continue;
        if (r.InterfaceAndOperStatusFlags.FilterInterface) continue;   // avoid duplicates
        if (!r.InterfaceAndOperStatusFlags.HardwareInterface) continue; // real adapters only
        in  += r.InOctets;
        out += r.OutOctets;
    }
    FreeMibTable(t);
    return true;
}

static std::wstring FormatSpeed(double bps) {
    wchar_t buf[32];
    if (bps < 1024.0)                    swprintf(buf, 32, L"%.0f B/s", bps);
    else if (bps < 1024.0 * 1024)        swprintf(buf, 32, L"%.1f KB/s", bps / 1024.0);
    else if (bps < 1024.0 * 1024 * 1024) swprintf(buf, 32, L"%.1f MB/s", bps / (1024.0 * 1024));
    else                                 swprintf(buf, 32, L"%.2f GB/s", bps / (1024.0 * 1024 * 1024));
    return buf;
}

// ---------- theme / autostart ----------
static bool TaskbarIsLight() {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v != 0;
}

static bool AutostartEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunName, RRF_RT_REG_SZ,
                        nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

static void SetAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring v = L"\"" + std::wstring(path) + L"\"";
        RegSetValueExW(k, kRunName, 0, REG_SZ, (const BYTE*)v.c_str(),
                       DWORD((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunName);
    }
    RegCloseKey(k);
}

// ---------- rendering (per-pixel alpha) ----------
static int Scale(int v) {
    HWND ref = g_hwnd ? g_hwnd : FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT dpi = ref ? GetDpiForWindow(ref) : 96;
    return MulDiv(v, dpi ? dpi : 96, 96);
}

static void Render() {
    if (!g_hwnd || g_w <= 0 || g_h <= 0) return;

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = g_w;
    bi.bmiHeader.biHeight = -g_h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, bmp);

    {
        Graphics g(mem);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        // Almost-transparent background so the window still catches mouse clicks.
        g.Clear(Color(1, 0, 0, 0));

        bool light = TaskbarIsLight();
        Color text = light ? Color(255, 20, 20, 20) : Color(255, 240, 240, 240);
        Color down = light ? Color(255, 0, 120, 60) : Color(255, 90, 220, 140);
        Color up   = light ? Color(255, 0, 90, 190) : Color(255, 110, 170, 255);

        float px = (float)Scale(12);
        FontFamily fam(L"Segoe UI");
        Font font(&fam, px, FontStyleRegular, UnitPixel);
        Font bold(&fam, px, FontStyleBold, UnitPixel);
        SolidBrush tb(text), db(down), ub(up);

        float lineH = px * 1.3f;
        float top = (g_h - lineH * 2) / 2.0f;
        StringFormat right; right.SetAlignment(StringAlignmentFar);
        RectF r1(0, top, (REAL)g_w - Scale(2), lineH);
        RectF r2(0, top + lineH, (REAL)g_w - Scale(2), lineH);

        std::wstring sd = FormatSpeed(g_down), su = FormatSpeed(g_up);
        g.DrawString(L"↓", -1, &bold, PointF((REAL)Scale(2), top), &db);
        g.DrawString(L"↑", -1, &bold, PointF((REAL)Scale(2), top + lineH), &ub);
        g.DrawString(sd.c_str(), -1, &font, r1, &right, &tb);
        g.DrawString(su.c_str(), -1, &font, r2, &right, &tb);
    }

    POINT src{0, 0};
    SIZE sz{g_w, g_h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(g_hwnd, screen, nullptr, &sz, mem, &src, 0, &bf, ULW_ALPHA);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

// ---------- widget window (child of the taskbar) ----------
static void Reposition();

// Make sure the widget exists and lives inside the current taskbar window.
// Explorer restarts destroy it together with the old taskbar; we recreate it.
static void EnsureOverlay() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return;
    if (g_hwnd && IsWindow(g_hwnd) && GetParent(g_hwnd) == tray) return;

    if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             kOverlayClass, L"ShowSpeed", WS_CHILD | WS_CLIPSIBLINGS,
                             0, 0, 1, 1, tray, nullptr, g_inst, nullptr);
    g_w = g_h = 0;   // force layout + redraw
    Reposition();
}

static void Reposition() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray || !g_hwnd || !IsWindow(g_hwnd)) return;

    RECT tb; GetWindowRect(tray, &tb);
    RECT notify = tb;
    HWND n = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    if (n) GetWindowRect(n, &notify);
    else   notify.left = tb.right - Scale(260);

    int w = Scale(92);
    int h = std::min<int>(tb.bottom - tb.top, Scale(44));
    POINT p{notify.left - w - Scale(4), tb.top + ((tb.bottom - tb.top) - h) / 2};
    ScreenToClient(tray, &p);   // child windows use parent-client coordinates

    RECT cur; GetWindowRect(g_hwnd, &cur);
    POINT cp{cur.left, cur.top}; ScreenToClient(tray, &cp);
    bool resized = w != g_w || h != g_h;
    bool moved   = cp.x != p.x || cp.y != p.y;
    bool hidden  = !IsWindowVisible(g_hwnd);
    bool covered = GetWindow(tray, GW_CHILD) != g_hwnd;   // a sibling is drawn above us
    if (!resized && !moved && !hidden && !covered) return;

    g_w = w; g_h = h;
    if (resized || hidden) Render();   // draw before showing, so no blank frame
    SetWindowPos(g_hwnd, HWND_TOP, p.x, p.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void ShowMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), CMD_AUTOSTART,
                L"Запускать при входе в Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_EXIT, L"Выход");
    POINT p; GetCursorPos(&p);
    SetForegroundWindow(g_ctrl);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                             p.x, p.y, 0, g_ctrl, nullptr);
    PostMessageW(g_ctrl, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == CMD_AUTOSTART) SetAutostart(!AutostartEnabled());
    else if (cmd == CMD_EXIT) DestroyWindow(g_ctrl);
}

static LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_RBUTTONUP:
        ShowMenu();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DESTROY:
        if (h == g_hwnd) g_hwnd = nullptr;   // e.g. Explorer restarted; timer recreates it
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void Sample() {
    ULONG64 in, out;
    if (!ReadCounters(in, out)) return;
    ULONGLONG now = GetTickCount64();
    double dt = (now - g_lastTick) / 1000.0;
    if (dt > 0 && g_lastTick) {
        // Counters may shrink when an adapter goes down — clamp to zero.
        g_down = in  >= g_lastIn  ? (in  - g_lastIn)  / dt : 0;
        g_up   = out >= g_lastOut ? (out - g_lastOut) / dt : 0;
    }
    g_lastIn = in; g_lastOut = out; g_lastTick = now;
}

// ---------- controller window (hidden, top-level) ----------
static LRESULT CALLBACK CtrlProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_msgTaskbarCreated && msg != 0) {
        EnsureOverlay();
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == TIMER_SPEED) { Sample(); Render(); }
        else if (wp == TIMER_POS) { EnsureOverlay(); Reposition(); }
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        g_w = g_h = 0;   // force re-layout and redraw (DPI, resolution, theme)
        Reposition(); Render();
        return 0;
    case WM_DESTROY:
        if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\ShowSpeedSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_inst = hi;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    GdiplusStartupInput gsi;
    ULONG_PTR gdiToken;
    GdiplusStartup(&gdiToken, &gsi, nullptr);

    WNDCLASSW wc{};
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpfnWndProc = CtrlProc;    wc.lpszClassName = kCtrlClass;    RegisterClassW(&wc);
    wc.lpfnWndProc = OverlayProc; wc.lpszClassName = kOverlayClass; RegisterClassW(&wc);

    // Hidden top-level window: never shown, but receives broadcasts like TaskbarCreated.
    g_ctrl = CreateWindowExW(WS_EX_TOOLWINDOW, kCtrlClass, L"ShowSpeed", WS_POPUP,
                             0, 0, 0, 0, nullptr, nullptr, hi, nullptr);

    Sample();
    EnsureOverlay();
    SetTimer(g_ctrl, TIMER_SPEED, 1000, nullptr);
    SetTimer(g_ctrl, TIMER_POS, 500, nullptr);   // follow the tray, recover after Explorer restarts

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    GdiplusShutdown(gdiToken);
    if (mutex) CloseHandle(mutex);
    return 0;
}
