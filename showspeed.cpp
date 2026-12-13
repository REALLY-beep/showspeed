// showspeed — real-time network speed on the Windows taskbar (left of the tray).
// Build: build.bat  (MSVC)
//
// The widget is a child window of the taskbar itself (Shell_TrayWnd), so it is
// shown exactly when the taskbar is shown: no z-order fights, no guessing about
// fullscreen apps. Layered child windows need the Windows 8+ manifest
// (showspeed.manifest), which build.bat embeds.
//
// Settings live in %APPDATA%\ShowSpeed\config.ini. They can be changed in the
// settings window (right-click → Настройки, or double-click the widget) or by
// editing the file; edits to the file are picked up automatically.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000000
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cwchar>
#include <algorithm>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")

using namespace Gdiplus;

static const wchar_t* kCtrlClass     = L"ShowSpeedController";
static const wchar_t* kOverlayClass  = L"ShowSpeedOverlay";
static const wchar_t* kSettingsClass = L"ShowSpeedSettings";
static const wchar_t* kRunKey  = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunName = L"ShowSpeed";

enum { TIMER_SPEED = 1, TIMER_POS = 2, TIMER_BG = 3 };
enum { CMD_SETTINGS = 100, CMD_AUTOSTART, CMD_EXIT };
enum { WM_APP_SETTINGS = WM_APP + 1 };   // second launch → open settings

// ============================================================ config

// Interface language default: Russian if Windows is in Russian, otherwise English.
static bool SystemIsRussian() { return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN; }

struct Config {
    bool     english   = !SystemIsRussian();   // interface language
    bool     bits      = false;          // false: KB/s, MB/s   true: Kbit/s, Mbit/s
    int      interval  = 1000;           // update period, ms
    wchar_t  font[LF_FACESIZE] = L"Segoe UI";
    int      fontPt    = 9;
    bool     bold      = false;
    bool     oneLine   = false;          // "↓ 1.2 MB/s  ↑ 300 KB/s" in one row
    bool     arrows    = true;
    bool     autoColor = true;           // follow light/dark taskbar theme
    COLORREF text      = RGB(240, 240, 240);
    COLORREF down      = RGB(90, 220, 140);
    COLORREF up        = RGB(110, 170, 255);
    int      offset    = 4;              // gap between widget and tray, px at 100% scale
    int      bgOpacity = 0;              // background in the taskbar colour: 0 = none … 100 = solid
};

static Config   g_cfg;

// ============================================================ interface strings (RU / EN)

enum Str {
    S_MENU_SETTINGS, S_AUTOSTART, S_EXIT, S_TITLE, S_LANGUAGE,
    S_UNITS, S_BYTES, S_BITS, S_INTERVAL, S_INT_05, S_INT_1, S_INT_2, S_INT_5,
    S_FONT, S_BOLD, S_ONELINE, S_ARROWS, S_COLORS, S_AUTOCOLOR,
    S_COL_TEXT, S_COL_DOWN, S_COL_UP, S_OFFSET, S_OPENINI, S_RESET, S_CLOSE, S_OPAQUE, S_BG_HINT, S_COUNT
};

static const wchar_t* const kStrings[S_COUNT][2] = {
    // { русский, English }
    {L"Настройки…",                      L"Settings…"},
    {L"Запускать при входе в Windows",   L"Start with Windows"},
    {L"Выход",                           L"Exit"},
    {L"ShowSpeed — настройки",           L"ShowSpeed — settings"},
    {L"Язык:",                           L"Language:"},
    {L"Единицы:",                        L"Units:"},
    {L"Байты (KB/s, MB/s)",              L"Bytes (KB/s, MB/s)"},
    {L"Биты (Kbit/s, Mbit/s)",           L"Bits (Kbit/s, Mbit/s)"},
    {L"Обновлять каждые:",               L"Update every:"},
    {L"0,5 секунды",                     L"0.5 seconds"},
    {L"1 секунду",                       L"1 second"},
    {L"2 секунды",                       L"2 seconds"},
    {L"5 секунд",                        L"5 seconds"},
    {L"Шрифт:",                          L"Font:"},
    {L", жирный",                        L", bold"},
    {L"В одну строку",                   L"One line"},
    {L"Показывать стрелки ↓ ↑",          L"Show arrows ↓ ↑"},
    {L"Цвета:",                          L"Colours:"},
    {L"Авто (по теме Windows)",          L"Auto (Windows theme)"},
    {L"Текст",                           L"Text"},
    {L"Загрузка",                        L"Download"},
    {L"Отдача",                          L"Upload"},
    {L"Отступ от трея, px:",             L"Offset from tray, px:"},
    {L"Открыть config.ini",              L"Open config.ini"},
    {L"Сбросить",                        L"Reset"},
    {L"Закрыть",                         L"Close"},
    {L"Фон, %:",                         L"Background, %:"},
    {L"0 — нет, 100 — сплошной",        L"0 = none, 100 = solid"},
};

static const wchar_t* T(Str s) { return kStrings[s][g_cfg.english ? 1 : 0]; }
static wchar_t  g_iniPath[MAX_PATH];
static FILETIME g_iniTime;              // last write time we know about

static void InitIniPath() {
    PWSTR appdata = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
        swprintf(g_iniPath, MAX_PATH, L"%s\\ShowSpeed", appdata);
        CreateDirectoryW(g_iniPath, nullptr);
        wcscat_s(g_iniPath, L"\\config.ini");
        CoTaskMemFree(appdata);
    }
}

static FILETIME IniWriteTime() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(g_iniPath, GetFileExInfoStandard, &a);
    return a.ftLastWriteTime;
}

static COLORREF ReadColor(const wchar_t* key, COLORREF def) {
    wchar_t buf[16];
    GetPrivateProfileStringW(L"Colors", key, L"", buf, 16, g_iniPath);
    unsigned r, g, b;
    if (swscanf_s(buf, L"#%02x%02x%02x", &r, &g, &b) == 3) return RGB(r, g, b);
    return def;
}

static void WriteColor(const wchar_t* key, COLORREF c) {
    wchar_t buf[16];
    swprintf(buf, 16, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    WritePrivateProfileStringW(L"Colors", key, buf, g_iniPath);
}

static int ReadInt(const wchar_t* sec, const wchar_t* key, int def, int lo, int hi) {
    return std::clamp((int)GetPrivateProfileIntW(sec, key, def, g_iniPath), lo, hi);
}

static void WriteInt(const wchar_t* sec, const wchar_t* key, int v) {
    wchar_t buf[16]; swprintf(buf, 16, L"%d", v);
    WritePrivateProfileStringW(sec, key, buf, g_iniPath);
}

static void SaveConfig() {
    const Config& c = g_cfg;
    WritePrivateProfileStringW(L"General", L"language", c.english ? L"en" : L"ru", g_iniPath);
    WritePrivateProfileStringW(L"Display", L"units", c.bits ? L"bits" : L"bytes", g_iniPath);
    WriteInt(L"Display", L"interval_ms", c.interval);
    WriteInt(L"Display", L"one_line", c.oneLine);
    WriteInt(L"Display", L"arrows", c.arrows);
    WriteInt(L"Display", L"offset_px", c.offset);
    WriteInt(L"Display", L"background_opacity", c.bgOpacity);
    WritePrivateProfileStringW(L"Display", L"background", nullptr, g_iniPath);   // old key
    WritePrivateProfileStringW(L"Font", L"name", c.font, g_iniPath);
    WriteInt(L"Font", L"size_pt", c.fontPt);
    WriteInt(L"Font", L"bold", c.bold);
    WritePrivateProfileStringW(L"Colors", L"auto", c.autoColor ? L"1" : L"0", g_iniPath);
    WriteColor(L"text", c.text);
    WriteColor(L"download", c.down);
    WriteColor(L"upload", c.up);
    g_iniTime = IniWriteTime();
}

static void LoadConfig() {
    Config d;   // defaults
    Config& c = g_cfg;
    wchar_t buf[LF_FACESIZE];
    GetPrivateProfileStringW(L"General", L"language", d.english ? L"en" : L"ru", buf, LF_FACESIZE, g_iniPath);
    c.english  = _wcsicmp(buf, L"en") == 0;
    GetPrivateProfileStringW(L"Display", L"units", L"bytes", buf, LF_FACESIZE, g_iniPath);
    c.bits     = _wcsicmp(buf, L"bits") == 0;
    c.interval = ReadInt(L"Display", L"interval_ms", d.interval, 250, 10000);
    c.oneLine  = ReadInt(L"Display", L"one_line", d.oneLine, 0, 1) != 0;
    c.arrows   = ReadInt(L"Display", L"arrows", d.arrows, 0, 1) != 0;
    c.offset   = ReadInt(L"Display", L"offset_px", d.offset, 0, 3000);
    // Older versions had background=taskbar (solid); keep it solid.
    GetPrivateProfileStringW(L"Display", L"background", L"", buf, LF_FACESIZE, g_iniPath);
    int oldDefault = _wcsicmp(buf, L"taskbar") == 0 ? 100 : d.bgOpacity;
    c.bgOpacity = ReadInt(L"Display", L"background_opacity", oldDefault, 0, 100);
    GetPrivateProfileStringW(L"Font", L"name", d.font, c.font, LF_FACESIZE, g_iniPath);
    c.fontPt   = ReadInt(L"Font", L"size_pt", d.fontPt, 6, 24);
    c.bold     = ReadInt(L"Font", L"bold", d.bold, 0, 1) != 0;
    c.autoColor = ReadInt(L"Colors", L"auto", d.autoColor, 0, 1) != 0;
    c.text     = ReadColor(L"text", d.text);
    c.down     = ReadColor(L"download", d.down);
    c.up       = ReadColor(L"upload", d.up);

    if (GetFileAttributesW(g_iniPath) == INVALID_FILE_ATTRIBUTES) SaveConfig();  // first run
    g_iniTime = IniWriteTime();
}

// ============================================================ globals

static HINSTANCE g_inst;
static HWND      g_ctrl;               // hidden top-level window: timers, menu, messages
static HWND      g_hwnd;               // the widget, child of the taskbar
static HWND      g_settings;           // settings window, when open
static UINT      g_msgTaskbarCreated;  // sent when Explorer restarts
static ULONG64   g_lastIn, g_lastOut;
static ULONGLONG g_lastTick;
static double    g_down, g_up;         // bytes per second
static int       g_w = 0, g_h = 0;     // widget size in physical pixels
static bool      g_relayout = true;    // font/units changed: re-measure the widget

// ============================================================ network counters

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

static std::wstring FormatSpeed(double bytesPerSec) {
    wchar_t buf[32];
    if (g_cfg.bits) {
        double v = bytesPerSec * 8;   // network speeds in bits use base 1000
        if (v < 1e3)      swprintf(buf, 32, L"%.0f bit/s", v);
        else if (v < 1e6) swprintf(buf, 32, L"%.1f Kbit/s", v / 1e3);
        else if (v < 1e9) swprintf(buf, 32, L"%.1f Mbit/s", v / 1e6);
        else              swprintf(buf, 32, L"%.2f Gbit/s", v / 1e9);
    } else {
        double v = bytesPerSec;
        if (v < 1024.0)                    swprintf(buf, 32, L"%.0f B/s", v);
        else if (v < 1024.0 * 1024)        swprintf(buf, 32, L"%.1f KB/s", v / 1024.0);
        else if (v < 1024.0 * 1024 * 1024) swprintf(buf, 32, L"%.1f MB/s", v / (1024.0 * 1024));
        else                               swprintf(buf, 32, L"%.2f GB/s", v / (1024.0 * 1024 * 1024));
    }
    return buf;
}

// ============================================================ theme / autostart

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
        // --autostart: a launch at sign-in never opens the settings window.
        std::wstring v = L"\"" + std::wstring(path) + L"\" --autostart";
        RegSetValueExW(k, kRunName, 0, REG_SZ, (const BYTE*)v.c_str(),
                       DWORD((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunName);
    }
    RegCloseKey(k);
}

// ============================================================ layout + rendering

static UINT TaskbarDpi() {
    HWND ref = g_hwnd ? g_hwnd : FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT dpi = ref ? GetDpiForWindow(ref) : 0;
    return dpi ? dpi : 96;
}
static int Scale(int v) { return MulDiv(v, TaskbarDpi(), 96); }

// Fonts for the widget. Falls back to Segoe UI if the chosen font isn't usable by GDI+.
struct WidgetFonts {
    FontFamily* fam; Font* text; Font* arrow;
    WidgetFonts() {
        fam = new FontFamily(g_cfg.font);
        if (fam->GetLastStatus() != Ok) { delete fam; fam = new FontFamily(L"Segoe UI"); }
        REAL px = g_cfg.fontPt * TaskbarDpi() / 72.0f;
        text  = new Font(fam, px, g_cfg.bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        arrow = new Font(fam, px, FontStyleBold, UnitPixel);
    }
    ~WidgetFonts() { delete arrow; delete text; delete fam; }
};

struct Metrics {
    float px;             // font size in pixels
    float arrowW;         // room for the ↓/↑ triangle (0 when arrows are off)
    float textW, lineH, gap;
    float fadeL, fadeR;   // soft background edges (0 when there is no background)
};
static Metrics g_m;

static void Measure() {
    HDC dc = GetDC(nullptr);
    {
        Graphics g(dc);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        WidgetFonts f;
        RectF box;
        // Widest text each unit system can produce.
        g.MeasureString(g_cfg.bits ? L"999.9 Mbit/s" : L"1023.9 KB/s", -1, f.text, PointF(0, 0), &box);
        g_m.textW = box.Width;
        g_m.lineH = f.text->GetHeight(&g);
        g_m.px = f.text->GetSize();
        g_m.arrowW = g_cfg.arrows ? roundf(g_m.px * 0.95f) : 0;
        g_m.gap = (float)Scale(8);
        bool bg = g_cfg.bgOpacity > 0;
        g_m.fadeL = bg ? (float)Scale(24) : 0;   // taskbar buttons fade out under the widget
        g_m.fadeR = bg ? (float)Scale(6) : 0;    // blend into the tray area
    }
    ReleaseDC(nullptr, dc);
}

static void Render();
// Taskbar background, one colour per pixel row (top to bottom). The taskbar
// isn't uniform: it has a lighter top border, may get lighter or more
// see-through towards the bottom (Start11, acrylic over the wallpaper), so a
// single colour shows up as a box. Copying the vertical profile matches it.
//
// It also changes all the time: a window maximised behind it, Start11 switching
// opacity, the wallpaper showing through. So it is re-sampled every 60 ms and
// the drawn colours glide towards the new ones instead of jumping.
struct RGBf { float r, g, b; };
static std::vector<RGBf>     g_bgTarget;   // last sample
static std::vector<RGBf>     g_bgCur;      // what is drawn, easing towards the target
static std::vector<COLORREF> g_bgRows;     // g_bgCur rounded, used by Render

// Sample right next to the widget: the gap between it and the tray (plus the
// tray's own left padding). Close by, so a translucent taskbar shows the same
// part of the wallpaper; per row take the median of the columns, so a single
// highlighted pixel (e.g. the hovered "^" button) can't tint the widget.
static bool SampleTaskbarRows() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray || !IsWindowVisible(tray)) return false;
    RECT tb; GetWindowRect(tray, &tb);
    RECT notify = tb;
    if (HWND n = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr)) GetWindowRect(n, &notify);
    else notify.left = tb.right - Scale(260);

    int x0 = notify.left, x1 = notify.left + Scale(2);
    if (g_hwnd && IsWindowVisible(g_hwnd)) {
        RECT wr; GetWindowRect(g_hwnd, &wr);
        if (notify.left - wr.right >= 2) x0 = wr.right;   // the gap, if there is one
    }
    int sw = std::clamp(x1 - x0, 1, 16), sh = tb.bottom - tb.top;
    if (sh <= 0) return false;

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = sw; bi.bmiHeader.biHeight = -sh;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, sw, sh, screen, x0, tb.top, SRCCOPY);
    GdiFlush();

    std::vector<RGBf> rows(sh);
    const BYTE* px = (const BYTE*)bits;
    BYTE cr[16], cg[16], cb[16];
    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            const BYTE* q = px + (y * sw + x) * 4;
            cb[x] = q[0]; cg[x] = q[1]; cr[x] = q[2];
        }
        std::nth_element(cr, cr + sw / 2, cr + sw);
        std::nth_element(cg, cg + sw / 2, cg + sw);
        std::nth_element(cb, cb + sw / 2, cb + sw);
        rows[y] = {(float)cr[sw / 2], (float)cg[sw / 2], (float)cb[sw / 2]};
    }
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(nullptr, screen);
    if (!ok) return false;
    g_bgTarget.swap(rows);
    return true;
}

// One background tick: sample, ease the drawn colours towards the sample
// (about a third of the way per tick: smooth, settles within ~0.3 s), and
// redraw only if what is on screen would actually change.
static void SampleTaskbarColor() {
    if (g_cfg.bgOpacity <= 0 || !g_hwnd) return;
    if (!SampleTaskbarRows()) return;

    if (g_bgCur.size() != g_bgTarget.size()) {
        g_bgCur = g_bgTarget;            // first sample or taskbar resized: no easing
    } else {
        const float k = 0.35f;
        for (size_t i = 0; i < g_bgCur.size(); ++i) {
            g_bgCur[i].r += (g_bgTarget[i].r - g_bgCur[i].r) * k;
            g_bgCur[i].g += (g_bgTarget[i].g - g_bgCur[i].g) * k;
            g_bgCur[i].b += (g_bgTarget[i].b - g_bgCur[i].b) * k;
        }
    }
    std::vector<COLORREF> rows(g_bgCur.size());
    for (size_t i = 0; i < rows.size(); ++i)
        rows[i] = RGB((BYTE)(g_bgCur[i].r + 0.5f), (BYTE)(g_bgCur[i].g + 0.5f), (BYTE)(g_bgCur[i].b + 0.5f));
    if (rows == g_bgRows) return;
    g_bgRows.swap(rows);
    Render();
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
        // Draw into the DIB as premultiplied ARGB, which is what UpdateLayeredWindow
        // expects; needed for a semi-transparent background to blend correctly.
        // Background, written pixel by pixel (premultiplied). Each row takes the
        // taskbar colour of that row; alpha follows the chosen opacity and fades in
        // from the left (ease-in, so buttons slide softly under the widget) and out
        // to the right. Alpha is never below 1: invisible, but the window still
        // catches mouse clicks.
        {
            BYTE* p = (BYTE*)bits;
            float a = g_cfg.bgOpacity * 255.0f / 100.0f;
            float fl = g_m.fadeL, fr = g_m.fadeR;
            size_t nrows = g_bgRows.size();
            for (int y = 0; y < g_h; ++y) {
                COLORREF c = nrows ? g_bgRows[std::min<size_t>(nrows - 1, (size_t)y * nrows / g_h)] : RGB(0, 0, 0);
                for (int x = 0; x < g_w; ++x) {
                    float k = 1.0f;
                    if (fl > 0 && x < fl) { float t = (x + 0.5f) / fl; k = t * t * (3 - 2 * t) * t; }
                    if (fr > 0 && x > g_w - fr) { float t = (g_w - x - 0.5f) / fr; k = std::min(k, std::max(0.0f, t)); }
                    int al = std::max(1, (int)(a * k + 0.5f));
                    if (!nrows) al = 1;
                    BYTE* q = p + (y * g_w + x) * 4;
                    q[0] = (BYTE)(GetBValue(c) * al / 255);
                    q[1] = (BYTE)(GetGValue(c) * al / 255);
                    q[2] = (BYTE)(GetRValue(c) * al / 255);
                    q[3] = (BYTE)al;
                }
            }
        }

        Bitmap canvas(g_w, g_h, g_w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        Graphics g(&canvas);
        // ClearType needs an opaque background; on a see-through one use plain
        // anti-aliasing (smoother than the grid-fitted variant).
        bool solid = g_cfg.bgOpacity >= 100 && !g_bgRows.empty();
        g.SetTextRenderingHint(solid ? TextRenderingHintClearTypeGridFit : TextRenderingHintAntiAlias);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);

        auto toColor = [](COLORREF c) { return Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); };
        Color text, down, up;
        if (g_cfg.autoColor) {
            bool light = TaskbarIsLight();
            text = light ? Color(255, 20, 20, 20) : Color(255, 240, 240, 240);
            down = light ? Color(255, 0, 120, 60) : Color(255, 90, 220, 140);
            up   = light ? Color(255, 0, 90, 190) : Color(255, 110, 170, 255);
        } else {
            text = toColor(g_cfg.text); down = toColor(g_cfg.down); up = toColor(g_cfg.up);
        }

        WidgetFonts f;
        SolidBrush tb(text), db(down), ub(up);
        StringFormat right; right.SetAlignment(StringAlignmentFar);
        std::wstring sd = FormatSpeed(g_down), su = FormatSpeed(g_up);

        float pad = (float)Scale(2);
        float blockW = g_m.arrowW + g_m.textW + pad;
        // Small filled triangle instead of the ↓/↑ glyph: crisp at any font and size.
        auto triangle = [&](float x, float y, bool down, SolidBrush& ab) {
            float tw = g_m.px * 0.62f, th = g_m.px * 0.40f;
            float cx = x + tw / 2 + pad, cy = y + g_m.lineH * 0.54f;   // digit centre line
            PointF pts[3];
            if (down) { pts[0] = {cx - tw / 2, cy - th / 2}; pts[1] = {cx + tw / 2, cy - th / 2}; pts[2] = {cx, cy + th / 2}; }
            else      { pts[0] = {cx - tw / 2, cy + th / 2}; pts[1] = {cx + tw / 2, cy + th / 2}; pts[2] = {cx, cy - th / 2}; }
            g.FillPolygon(&ab, pts, 3);
        };
        auto block = [&](float x, float y, bool down, SolidBrush& ab, const std::wstring& s) {
            if (g_cfg.arrows) triangle(x, y, down, ab);
            RectF r(x, y, blockW, g_m.lineH);
            g.DrawString(s.c_str(), -1, f.text, r, &right, &tb);
        };

        float x0 = g_m.fadeL + pad;   // content starts after the soft left edge
        if (g_cfg.oneLine) {
            float y = (g_h - g_m.lineH) / 2;
            block(x0, y, true, db, sd);
            block(x0 + blockW + g_m.gap, y, false, ub, su);
        } else {
            float top = (g_h - g_m.lineH * 2) / 2;
            block(x0, top, true, db, sd);
            block(x0, top + g_m.lineH, false, ub, su);
        }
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

// ============================================================ widget window (child of the taskbar)

static void Reposition();
static void HookTaskbar();

// Make sure the widget exists as a child window of the current taskbar.
// Being part of the taskbar is the only reliable way to stay on it: while the
// Start menu or a flyout is open, Windows lifts the taskbar into a z-order band
// that no ordinary window (topmost or owned) can get above. As a child, the
// widget simply moves, shows and hides with the taskbar, fullscreen apps included.
// Explorer restarts destroy it together with the old taskbar; we recreate it.
static void EnsureOverlay() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) return;
    if (g_hwnd && IsWindow(g_hwnd) && GetParent(g_hwnd) == tray) return;

    if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
    g_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                             kOverlayClass, L"ShowSpeed", WS_CHILD | WS_CLIPSIBLINGS,
                             0, 0, 1, 1, tray, nullptr, g_inst, nullptr);
    g_w = g_h = 0;
    g_relayout = true;
    g_bgRows.clear(); g_bgCur.clear();
    Reposition();
    HookTaskbar();
}

static void Reposition() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray || !g_hwnd || !IsWindow(g_hwnd)) return;

    if (g_relayout) { Measure(); g_relayout = false; g_w = 0; }

    RECT tb; GetWindowRect(tray, &tb);
    RECT notify = tb;
    HWND n = FindWindowExW(tray, nullptr, L"TrayNotifyWnd", nullptr);
    if (n) GetWindowRect(n, &notify);
    else   notify.left = tb.right - Scale(260);

    float pad = (float)Scale(2);
    float blockW = g_m.arrowW + g_m.textW + pad;
    float content = g_cfg.oneLine ? pad + blockW * 2 + g_m.gap + pad : pad + blockW + pad;
    int w = (int)ceilf(g_m.fadeL + content + g_m.fadeR * 0.5f);
    int h = tb.bottom - tb.top;
    POINT p{notify.left - w - Scale(g_cfg.offset), tb.top};
    ScreenToClient(tray, &p);   // child windows use parent-client coordinates

    RECT cur; GetWindowRect(g_hwnd, &cur);
    POINT cp{cur.left, cur.top}; ScreenToClient(tray, &cp);
    bool resized = w != g_w || h != g_h;
    bool moved   = cp.x != p.x || cp.y != p.y;
    bool hidden  = !IsWindowVisible(g_hwnd);
    bool covered = GetWindow(tray, GW_CHILD) != g_hwnd;   // a sibling is above us
    if (!resized && !moved && !hidden && !covered) return;

    g_w = w; g_h = h;
    if (resized || hidden) Render();   // draw before showing, so no blank frame
    SetWindowPos(g_hwnd, HWND_TOP, p.x, p.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Explorer / Start11 re-stack the taskbar's own child windows whenever its
// buttons change (a window opens or closes), which puts the task list above
// the widget. Listen for z-order and layout changes inside the taskbar's
// process and put the widget back on top at once, instead of waiting for the
// timer (that was the "disappears for a second").
static HWINEVENTHOOK g_hookReorder, g_hookLocation;
static DWORD         g_hookPid;

static void CALLBACK OnTaskbarEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW && idObject != OBJID_CLIENT) return;
    if (!g_hwnd || hwnd == g_hwnd) return;
    HWND tray = GetParent(g_hwnd);
    if (hwnd != tray && GetAncestor(hwnd, GA_ROOT) != tray) return;   // not part of the taskbar
    Reposition();
}

static void HookTaskbar() {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (tray) GetWindowThreadProcessId(tray, &pid);
    if (!pid || pid == g_hookPid) return;   // same Explorer as before
    if (g_hookReorder)  UnhookWinEvent(g_hookReorder);
    if (g_hookLocation) UnhookWinEvent(g_hookLocation);
    g_hookReorder  = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, nullptr,
                                     OnTaskbarEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
    g_hookLocation = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                     OnTaskbarEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
    g_hookPid = pid;
}

// Call after any setting changed: re-measure, redraw, restart the timer.
static void ApplyConfig() {
    g_relayout = true;
    Reposition();
    Render();
    SetTimer(g_ctrl, TIMER_SPEED, g_cfg.interval, nullptr);
}

// ============================================================ settings window

enum {
    IDC_BYTES = 200, IDC_BITS, IDC_INTERVAL, IDC_FONT, IDC_ONELINE, IDC_ARROWS,
    IDC_AUTOCOLOR, IDC_COL_TEXT, IDC_COL_DOWN, IDC_COL_UP, IDC_OFFSET, IDC_OFFSET_SPIN,
    IDC_AUTOSTART, IDC_OPENINI, IDC_RESET, IDC_CLOSE, IDC_LANG, IDC_OPAQUE, IDC_OPAQUE_SPIN
};

static const int kIntervals[] = {500, 1000, 2000, 5000};
static HFONT g_uiFont;
static bool  g_filling;   // true while we set control values ourselves

static std::wstring FontLabel() {
    wchar_t buf[96];
    swprintf(buf, 96, L"%s, %d pt%s", g_cfg.font, g_cfg.fontPt, g_cfg.bold ? T(S_BOLD) : L"");
    return buf;
}

static void FillSettings(HWND w) {
    g_filling = true;
    ComboBox_SetCurSel(GetDlgItem(w, IDC_LANG), g_cfg.english ? 1 : 0);
    CheckRadioButton(w, IDC_BYTES, IDC_BITS, g_cfg.bits ? IDC_BITS : IDC_BYTES);
    HWND cb = GetDlgItem(w, IDC_INTERVAL);
    int sel = 1;
    for (int i = 0; i < 4; ++i) if (kIntervals[i] == g_cfg.interval) sel = i;
    ComboBox_SetCurSel(cb, sel);
    SetDlgItemTextW(w, IDC_FONT, FontLabel().c_str());
    CheckDlgButton(w, IDC_ONELINE, g_cfg.oneLine);
    CheckDlgButton(w, IDC_ARROWS, g_cfg.arrows);
    CheckDlgButton(w, IDC_AUTOCOLOR, g_cfg.autoColor);
    SetDlgItemInt(w, IDC_OPAQUE, g_cfg.bgOpacity, FALSE);
    for (int id : {IDC_COL_TEXT, IDC_COL_DOWN, IDC_COL_UP}) {
        EnableWindow(GetDlgItem(w, id), !g_cfg.autoColor);
        InvalidateRect(GetDlgItem(w, id), nullptr, TRUE);
    }
    SetDlgItemInt(w, IDC_OFFSET, g_cfg.offset, FALSE);
    CheckDlgButton(w, IDC_AUTOSTART, AutostartEnabled());
    g_filling = false;
}

static void Changed() { SaveConfig(); ApplyConfig(); }

static bool PickColor(HWND owner, COLORREF& c) {
    static COLORREF custom[16];
    CHOOSECOLORW cc{sizeof(cc)};
    cc.hwndOwner = owner;
    cc.rgbResult = c;
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&cc)) return false;
    c = cc.rgbResult;
    return true;
}

static bool PickFont(HWND owner) {
    HDC dc = GetDC(owner);
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(g_cfg.fontPt, GetDeviceCaps(dc, LOGPIXELSY), 72);
    lf.lfWeight = g_cfg.bold ? FW_BOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, g_cfg.font);
    ReleaseDC(owner, dc);

    CHOOSEFONTW cf{sizeof(cf)};
    cf.hwndOwner = owner;
    cf.lpLogFont = &lf;
    cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS | CF_LIMITSIZE;
    cf.nSizeMin = 6;
    cf.nSizeMax = 24;
    if (!ChooseFontW(&cf)) return false;
    wcscpy_s(g_cfg.font, lf.lfFaceName);
    g_cfg.fontPt = std::clamp(cf.iPointSize / 10, 6, 24);
    g_cfg.bold = lf.lfWeight >= FW_SEMIBOLD;
    return true;
}

static void BuildSettings(HWND w) {
    UINT dpi = GetDpiForWindow(w);
    auto S = [dpi](int v) { return MulDiv(v, dpi, 96); };

    NONCLIENTMETRICSW ncm{sizeof(ncm)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dpi);
    if (g_uiFont) DeleteObject(g_uiFont);
    g_uiFont = CreateFontIndirectW(&ncm.lfMessageFont);

    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id,
                   int x, int y, int cw, int ch, DWORD ex = 0) {
        HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style,
                                 S(x), S(y), S(cw), S(ch), w, (HMENU)(INT_PTR)id, g_inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)g_uiFont, FALSE);
        return c;
    };
    const int L = 16, C = 150, CW = 258, RH = 30;
    int y = 16;

    add(L"STATIC", T(S_LANGUAGE), 0, -1, L, y + 3, 130, 20);
    HWND lang = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_GROUP, IDC_LANG, C, y, 120, 120);
    ComboBox_AddString(lang, L"Русский");
    ComboBox_AddString(lang, L"English");
    y += RH + 4;

    add(L"STATIC", T(S_UNITS), 0, -1, L, y + 3, 130, 20);
    add(L"BUTTON", T(S_BYTES), BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, IDC_BYTES, C, y, CW, 22);
    y += 24;
    add(L"BUTTON", T(S_BITS), BS_AUTORADIOBUTTON, IDC_BITS, C, y, CW, 22);
    y += RH + 4;

    add(L"STATIC", T(S_INTERVAL), 0, -1, L, y + 3, 130, 20);
    HWND cb = add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP | WS_GROUP,
                  IDC_INTERVAL, C, y, 120, 200);
    for (Str s : {S_INT_05, S_INT_1, S_INT_2, S_INT_5})
        ComboBox_AddString(cb, T(s));
    y += RH + 4;

    add(L"STATIC", T(S_FONT), 0, -1, L, y + 4, 130, 20);
    add(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, IDC_FONT, C, y, CW, 26);
    y += RH + 4;

    add(L"BUTTON", T(S_ONELINE), BS_AUTOCHECKBOX | WS_TABSTOP, IDC_ONELINE, C, y, CW, 22);
    y += 26;
    add(L"BUTTON", T(S_ARROWS), BS_AUTOCHECKBOX | WS_TABSTOP, IDC_ARROWS, C, y, CW, 22);
    y += RH + 4;

    add(L"STATIC", T(S_COLORS), 0, -1, L, y + 3, 130, 20);
    add(L"BUTTON", T(S_AUTOCOLOR), BS_AUTOCHECKBOX | WS_TABSTOP, IDC_AUTOCOLOR, C, y, CW, 22);
    y += 28;
    add(L"BUTTON", T(S_COL_TEXT), BS_OWNERDRAW | WS_TABSTOP, IDC_COL_TEXT, C,       y, 76, 26);
    add(L"BUTTON", T(S_COL_DOWN), BS_OWNERDRAW | WS_TABSTOP, IDC_COL_DOWN, C + 80,  y, 92, 26);
    add(L"BUTTON", T(S_COL_UP), BS_OWNERDRAW | WS_TABSTOP, IDC_COL_UP,   C + 176, y, 82, 26);
    y += RH + 4;

    add(L"STATIC", T(S_OPAQUE), 0, -1, L, y + 3, 130, 20);
    HWND bgEd = add(L"EDIT", L"", ES_NUMBER | WS_BORDER | WS_TABSTOP, IDC_OPAQUE, C, y, 70, 24);
    HWND bgSpin = CreateWindowExW(0, UPDOWN_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS,
        0, 0, 0, 0, w, (HMENU)IDC_OPAQUE_SPIN, g_inst, nullptr);
    SendMessageW(bgSpin, UDM_SETBUDDY, (WPARAM)bgEd, 0);
    SendMessageW(bgSpin, UDM_SETRANGE32, 0, 100);
    SendMessageW(bgEd, EM_SETLIMITTEXT, 3, 0);
    add(L"STATIC", T(S_BG_HINT), 0, -1, C + 78, y + 3, CW - 78, 20);
    y += RH + 4;

    add(L"STATIC", T(S_OFFSET), 0, -1, L, y + 3, 130, 20);
    HWND ed = add(L"EDIT", L"", ES_NUMBER | WS_BORDER | WS_TABSTOP, IDC_OFFSET, C, y, 70, 24);
    HWND spin = CreateWindowExW(0, UPDOWN_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
        0, 0, 0, 0, w, (HMENU)IDC_OFFSET_SPIN, g_inst, nullptr);
    SendMessageW(spin, UDM_SETBUDDY, (WPARAM)ed, 0);
    SendMessageW(spin, UDM_SETRANGE32, 0, 3000);
    SendMessageW(ed, EM_SETLIMITTEXT, 4, 0);
    y += RH + 4;

    add(L"BUTTON", T(S_AUTOSTART), BS_AUTOCHECKBOX | WS_TABSTOP, IDC_AUTOSTART, L, y, 300, 22);
    y += RH + 10;

    add(L"BUTTON", T(S_OPENINI), BS_PUSHBUTTON | WS_TABSTOP, IDC_OPENINI, L, y, 130, 28);
    add(L"BUTTON", T(S_RESET), BS_PUSHBUTTON | WS_TABSTOP, IDC_RESET,   C + CW - 210, y, 100, 28);
    add(L"BUTTON", T(S_CLOSE), BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_CLOSE, C + CW - 100, y, 100, 28);
    y += 28 + 16;

    // Size the window so the client area fits the controls.
    RECT r{0, 0, S(C + CW + L), S(y)};
    AdjustWindowRectExForDpi(&r, GetWindowLongW(w, GWL_STYLE), FALSE, GetWindowLongW(w, GWL_EXSTYLE), dpi);
    SetWindowPos(w, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);

    FillSettings(w);
}

static void DrawColorButton(const DRAWITEMSTRUCT* d) {
    COLORREF c = d->CtlID == IDC_COL_TEXT ? g_cfg.text : d->CtlID == IDC_COL_DOWN ? g_cfg.down : g_cfg.up;
    bool enabled = !(d->itemState & ODS_DISABLED);
    RECT r = d->rcItem;
    FillRect(d->hDC, &r, GetSysColorBrush(COLOR_BTNFACE));
    DrawEdge(d->hDC, &r, (d->itemState & ODS_SELECTED) ? EDGE_SUNKEN : EDGE_RAISED, BF_RECT | BF_ADJUST);

    // Colour swatch on the left, caption on the right.
    int sw = (r.bottom - r.top) - 6;
    RECT s{r.left + 3, r.top + 3, r.left + 3 + sw, r.bottom - 3};
    HBRUSH b = CreateSolidBrush(enabled ? c : GetSysColor(COLOR_BTNSHADOW));
    FillRect(d->hDC, &s, b);
    DeleteObject(b);
    FrameRect(d->hDC, &s, GetSysColorBrush(COLOR_WINDOWFRAME));

    wchar_t text[32]; GetWindowTextW(d->hwndItem, text, 32);
    RECT t{s.right + 4, r.top, r.right, r.bottom};
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, GetSysColor(enabled ? COLOR_BTNTEXT : COLOR_GRAYTEXT));
    HGDIOBJ of = SelectObject(d->hDC, g_uiFont);
    DrawTextW(d->hDC, text, -1, &t, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    SelectObject(d->hDC, of);
    if (d->itemState & ODS_FOCUS) { RECT f = d->rcItem; InflateRect(&f, -3, -3); DrawFocusRect(d->hDC, &f); }
}

static void BuildSettings(HWND w);

// Recreate all controls, e.g. after a language or DPI change.
static void RebuildSettings(HWND w) {
    for (HWND c = GetWindow(w, GW_CHILD); c; c = GetWindow(w, GW_CHILD)) DestroyWindow(c);
    SetWindowTextW(w, T(S_TITLE));
    BuildSettings(w);
}

static LRESULT CALLBACK SettingsProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        BuildSettings(w);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
    case WM_DRAWITEM:
        DrawColorButton((const DRAWITEMSTRUCT*)lp);
        return TRUE;
    case WM_COMMAND: {
        if (g_filling) return 0;
        int id = LOWORD(wp), code = HIWORD(wp);
        switch (id) {
        case IDC_LANG:
            if (code == CBN_SELCHANGE) {
                g_cfg.english = ComboBox_GetCurSel(GetDlgItem(w, IDC_LANG)) == 1;
                SaveConfig();
                RebuildSettings(w);
            }
            break;
        case IDC_BYTES: case IDC_BITS:
            g_cfg.bits = IsDlgButtonChecked(w, IDC_BITS) == BST_CHECKED; Changed(); break;
        case IDC_INTERVAL:
            if (code == CBN_SELCHANGE) {
                int i = ComboBox_GetCurSel(GetDlgItem(w, IDC_INTERVAL));
                if (i >= 0 && i < 4) { g_cfg.interval = kIntervals[i]; Changed(); }
            }
            break;
        case IDC_FONT:
            if (PickFont(w)) { SetDlgItemTextW(w, IDC_FONT, FontLabel().c_str()); Changed(); }
            break;
        case IDC_ONELINE: g_cfg.oneLine = IsDlgButtonChecked(w, id) == BST_CHECKED; Changed(); break;
        case IDC_ARROWS:  g_cfg.arrows  = IsDlgButtonChecked(w, id) == BST_CHECKED; Changed(); break;
        case IDC_OPAQUE:
            if (code == EN_CHANGE) {
                BOOL ok; UINT v = GetDlgItemInt(w, IDC_OPAQUE, &ok, FALSE);
                if (ok) {
                    g_cfg.bgOpacity = std::min<UINT>(v, 100);
                    if (v > 100) {   // show the value that is actually used
                        g_filling = true; SetDlgItemInt(w, IDC_OPAQUE, 100, FALSE); g_filling = false;
                    }
                    Changed(); SampleTaskbarColor();
                }
            }
            break;
        case IDC_AUTOCOLOR:
            g_cfg.autoColor = IsDlgButtonChecked(w, id) == BST_CHECKED;
            FillSettings(w); Changed();
            break;
        case IDC_COL_TEXT: if (PickColor(w, g_cfg.text)) { InvalidateRect((HWND)lp, nullptr, TRUE); Changed(); } break;
        case IDC_COL_DOWN: if (PickColor(w, g_cfg.down)) { InvalidateRect((HWND)lp, nullptr, TRUE); Changed(); } break;
        case IDC_COL_UP:   if (PickColor(w, g_cfg.up))   { InvalidateRect((HWND)lp, nullptr, TRUE); Changed(); } break;
        case IDC_OFFSET:
            if (code == EN_CHANGE) {
                BOOL ok; UINT v = GetDlgItemInt(w, IDC_OFFSET, &ok, FALSE);
                if (ok) {
                    g_cfg.offset = std::min<UINT>(v, 3000);
                    if (v > 3000) { g_filling = true; SetDlgItemInt(w, IDC_OFFSET, 3000, FALSE); g_filling = false; }
                    Changed();
                }
            }
            break;
        case IDC_AUTOSTART: SetAutostart(IsDlgButtonChecked(w, id) == BST_CHECKED); break;
        case IDC_OPENINI: {
            // Open with whatever app is associated with .ini files; if none, Notepad.
            SaveConfig();   // make sure the file exists
            if ((INT_PTR)ShellExecuteW(w, L"open", g_iniPath, nullptr, nullptr, SW_SHOWNORMAL) <= 32) {
                std::wstring arg = L"\"" + std::wstring(g_iniPath) + L"\"";
                ShellExecuteW(w, L"open", L"notepad.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
            }
            break;
        }
        case IDC_RESET:     g_cfg = Config(); FillSettings(w); Changed(); break;
        case IDC_CLOSE: case IDCANCEL: DestroyWindow(w); break;
        }
        return 0;
    }
    case WM_DPICHANGED: {
        // Rebuild the controls at the new scale.
        RECT* r = (RECT*)lp;
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        RebuildSettings(w);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        g_settings = nullptr;
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static void OpenSettings() {
    if (g_settings) {
        ShowWindow(g_settings, SW_RESTORE);
        SetForegroundWindow(g_settings);
        return;
    }
    POINT pt; GetCursorPos(&pt);
    g_settings = CreateWindowExW(0, kSettingsClass, T(S_TITLE),
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 400, 500,
                                 nullptr, nullptr, g_inst, nullptr);
    // Place it above the taskbar, near the widget, fully on screen.
    RECT r; GetWindowRect(g_settings, &r);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    int x = std::clamp<int>(pt.x - ww / 2, mi.rcWork.left, mi.rcWork.right - ww);
    int y = mi.rcWork.bottom - wh - 12;
    SetWindowPos(g_settings, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ShowWindow(g_settings, SW_SHOW);
    SetForegroundWindow(g_settings);
}

// ============================================================ menu + widget proc

// Popup menus follow the Windows app theme (dark/light). Win32 menus are light
// by default; uxtheme exports, by ordinal only, the switch Explorer itself uses.
// If they are missing (very old Windows) menus just stay light.
static void EnableDarkMenus(HWND owner) {
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn    = int  (WINAPI*)(int);          // #135
    using AllowDarkModeForWindowFn = bool (WINAPI*)(HWND, bool);   // #133
    using FlushMenuThemesFn        = void (WINAPI*)();             // #136
    auto setMode  = (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto allowWnd = (AllowDarkModeForWindowFn)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    auto flush    = (FlushMenuThemesFn)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (setMode) setMode(1);                 // 1 = AllowDark: dark when Windows apps are dark
    if (allowWnd && owner) allowWnd(owner, true);
    if (flush) flush();
}

static void ShowMenu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CMD_SETTINGS, T(S_MENU_SETTINGS));
    AppendMenuW(m, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), CMD_AUTOSTART,
                T(S_AUTOSTART));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CMD_EXIT, T(S_EXIT));
    SetMenuDefaultItem(m, CMD_SETTINGS, FALSE);
    POINT p; GetCursorPos(&p);
    SetForegroundWindow(g_ctrl);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                             p.x, p.y, 0, g_ctrl, nullptr);
    PostMessageW(g_ctrl, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == CMD_SETTINGS) OpenSettings();
    else if (cmd == CMD_AUTOSTART) {
        SetAutostart(!AutostartEnabled());
        if (g_settings) FillSettings(g_settings);
    }
    else if (cmd == CMD_EXIT) DestroyWindow(g_ctrl);
}

static LRESULT CALLBACK OverlayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_RBUTTONUP:
        ShowMenu();
        return 0;
    case WM_LBUTTONDBLCLK:
        OpenSettings();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_DESTROY:
        if (h == g_hwnd) g_hwnd = nullptr;   // e.g. Explorer restarted; timer recreates it
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ============================================================ controller window (hidden, top-level)

static LRESULT CALLBACK CtrlProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_msgTaskbarCreated && msg != 0) {
        EnsureOverlay();
        return 0;
    }
    switch (msg) {
    case WM_APP_SETTINGS:
        OpenSettings();
        return 0;
    case WM_TIMER:
        if (wp == TIMER_SPEED) { Sample(); Render(); }
        else if (wp == TIMER_BG) SampleTaskbarColor();
        else if (wp == TIMER_POS) {
            EnsureOverlay();
            Reposition();
            // config.ini edited by hand? Reload it.
            FILETIME t = IniWriteTime();
            if (CompareFileTime(&t, &g_iniTime) != 0) {
                bool wasEnglish = g_cfg.english;
                LoadConfig();
                ApplyConfig();
                if (g_settings) {
                    if (wasEnglish != g_cfg.english) RebuildSettings(g_settings);
                    else FillSettings(g_settings);
                }
            }
        }
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (msg == WM_SETTINGCHANGE) EnableDarkMenus(g_ctrl);   // light/dark switch
        ApplyConfig();   // DPI, resolution or theme changed
        return 0;
    case WM_DESTROY:
        if (g_settings) DestroyWindow(g_settings);
        if (g_hwnd && IsWindow(g_hwnd)) DestroyWindow(g_hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR cmdLine, int) {
    bool autostart = cmdLine && wcsstr(cmdLine, L"--autostart");
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\ShowSpeedSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Started at sign-in while already running (e.g. a second autostart entry): stay quiet.
        if (autostart) return 0;
        // Started by the user while already running: open the settings window.
        if (HWND other = FindWindowW(kCtrlClass, nullptr)) {
            DWORD pid = 0; GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, WM_APP_SETTINGS, 0, 0);
        }
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_inst = hi;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS};
    InitCommonControlsEx(&icc);

    InitIniPath();
    LoadConfig();

    // Older versions registered autostart without --autostart: rewrite the entry
    // (it also follows the exe if it was moved).
    if (AutostartEnabled()) SetAutostart(true);

    GdiplusStartupInput gsi;
    ULONG_PTR gdiToken;
    GdiplusStartup(&gdiToken, &gsi, nullptr);

    WNDCLASSW wc{};
    wc.hInstance = hi;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpfnWndProc = CtrlProc;    wc.lpszClassName = kCtrlClass;    RegisterClassW(&wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = OverlayProc; wc.lpszClassName = kOverlayClass; RegisterClassW(&wc);
    wc.style = 0;
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpfnWndProc = SettingsProc; wc.lpszClassName = kSettingsClass; RegisterClassW(&wc);

    // Hidden top-level window: never shown, but receives broadcasts like TaskbarCreated.
    g_ctrl = CreateWindowExW(WS_EX_TOOLWINDOW, kCtrlClass, L"ShowSpeed", WS_POPUP,
                             0, 0, 0, 0, nullptr, nullptr, hi, nullptr);
    EnableDarkMenus(g_ctrl);

    Sample();
    EnsureOverlay();
    SampleTaskbarColor();
    SetTimer(g_ctrl, TIMER_SPEED, g_cfg.interval, nullptr);
    SetTimer(g_ctrl, TIMER_POS, 250, nullptr);
    SetTimer(g_ctrl, TIMER_BG, 60, nullptr);     // follow the taskbar colour closely   // follow the tray, recover, watch config.ini

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0)) {
        if (g_settings && IsDialogMessageW(g_settings, &m)) continue;   // Tab, Enter, Esc
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    GdiplusShutdown(gdiToken);
    if (g_uiFont) DeleteObject(g_uiFont);
    if (mutex) CloseHandle(mutex);
    return 0;
}
