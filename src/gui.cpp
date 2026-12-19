#include "core.h"

#include <algorithm>
#include <atomic>
#include <commctrl.h>
#include <commdlg.h>
#include <cwctype>
#include <dwmapi.h>
#include <memory>
#include <shellapi.h>
#include <stdexcept>
#include <thread>
#include <uxtheme.h>

// GDI+ needs objidl.h first, and expects min and max, which NOMINMAX removes.
#include <objidl.h>
namespace Gdiplus
{
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

// The desktop interface: one fixed-size window of standard controls on a custom-painted
// dark surface. Buttons, the switch and the status line are owner drawn. Waiting and
// injection run on a worker thread, which posts its result back as WM_APP; only the UI
// thread touches controls and the profile config.

namespace
{

// Control IDs. tests/gui-smoke.ps1 uses the numeric values of Processes, Dll, Inject and Status.
enum ControlId
{
    Profiles = 100,
    Save = 103,
    Delete = 104,
    Processes = 105,
    Refresh = 106,
    Dll = 107,
    Browse = 108,
    Wait = 109,
    Inject = 110,
    Status = 111,
    ControlEnd
};

// Layout in pixels at 96 DPI.
constexpr int clientWidth = 480, clientHeight = 486;
constexpr int rowHeight = 34;
constexpr DWORD windowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;

// Not defined by older Windows SDKs.
constexpr DWORD dwmUseImmersiveDarkMode = 20;

namespace color
{
constexpr COLORREF background = RGB(16, 18, 22);
constexpr COLORREF card = RGB(24, 27, 32);
constexpr COLORREF cardBorder = RGB(36, 40, 47);
constexpr COLORREF field = RGB(32, 36, 43);
constexpr COLORREF fieldHover = RGB(42, 47, 56);
constexpr COLORREF fieldBorder = RGB(50, 56, 66);
constexpr COLORREF text = RGB(230, 233, 238);
constexpr COLORREF muted = RGB(139, 147, 160);
constexpr COLORREF disabled = RGB(88, 95, 106);
constexpr COLORREF accent = RGB(17, 94, 89);
constexpr COLORREF accentHover = RGB(21, 112, 106);
constexpr COLORREF accentPressed = RGB(13, 76, 72);
constexpr COLORREF focus = RGB(45, 150, 138);
constexpr COLORREF success = RGB(63, 185, 80);
constexpr COLORREF error = RGB(248, 81, 73);
} // namespace color

enum class Font
{
    Body,
    Title,
    Label,
    Small,
    Icon,
    Chevron
};

enum class Tone
{
    Neutral,
    Busy,
    Success,
    Error
};

struct Placement
{
    HWND handle;
    int x, y, width, height;
    Font font;
    COLORREF surface, foreground;
};

struct Box
{
    int x, y, width, height;
};

struct Result
{
    bool ok;
    std::wstring message;
};

HWND window, tooltip, hovered;
HWND controls[ControlEnd]{};
std::vector<Placement> layout;
const Box cards[] = {{20, 60, 440, 86}, {20, 158, 440, 200}};
const Box dllField = {36, 268, 366, rowHeight};
HFONT fonts[6]{};
int lineHeight = 20;
HBRUSH backgroundBrush, cardBrush, fieldBrush;
app::Config config;
std::thread worker;
std::atomic<bool> cancel{false};
bool busy = false, waitForProcess = false, dllFocused = false;
Tone tone = Tone::Neutral;
UINT dpi = USER_DEFAULT_SCREEN_DPI;
ULONG_PTR gdiplusToken;

int scale(int value)
{
    return MulDiv(value, dpi, USER_DEFAULT_SCREEN_DPI);
}

RECT scaled(const Box &box)
{
    return {scale(box.x), scale(box.y), scale(box.x + box.width), scale(box.y + box.height)};
}

std::wstring text(HWND handle)
{
    int length = GetWindowTextLengthW(handle);
    std::wstring value(length + 1, L'\0');
    GetWindowTextW(handle, value.data(), length + 1);
    value.resize(length);
    return value;
}

std::wstring widen(const char *message)
{
    int length = MultiByteToWideChar(CP_ACP, 0, message, -1, nullptr, 0);
    std::wstring value(length > 0 ? length : 1, L'\0');
    MultiByteToWideChar(CP_ACP, 0, message, -1, value.data(), length);
    value.resize(value.size() - 1);
    return value;
}

void status(const std::wstring &message, Tone kind = Tone::Neutral)
{
    tone = kind;
    SetWindowTextW(controls[Status], message.c_str());
    InvalidateRect(controls[Status], nullptr, TRUE);
}

// Process list entries read "name.exe (1234)". Splits one into its name and ID; plain
// names give an ID of 0.
void parseTarget(const std::wstring &value, std::wstring &name, DWORD &pid)
{
    name = value;
    pid = 0;
    size_t open = value.rfind(L" (");
    if (open == std::wstring::npos || value.size() < open + 4 || value.back() != L')')
        return;
    std::wstring digits = value.substr(open + 2, value.size() - open - 3);
    for (wchar_t c : digits)
        if (!std::iswdigit(c))
            return;
    name = value.substr(0, open);
    pid = std::wcstoul(digits.c_str(), nullptr, 10);
}

std::wstring targetName()
{
    std::wstring name;
    DWORD pid;
    parseTarget(text(controls[Processes]), name, pid);
    return name;
}

// Drawing

Gdiplus::Color gdiColor(COLORREF value)
{
    return Gdiplus::Color(255, GetRValue(value), GetGValue(value), GetBValue(value));
}

void roundedPath(Gdiplus::GraphicsPath &path, const RECT &rect, float radius)
{
    float x = static_cast<float>(rect.left), y = static_cast<float>(rect.top);
    float w = static_cast<float>(rect.right - rect.left) - 1,
          h = static_cast<float>(rect.bottom - rect.top) - 1;
    float d = std::min(radius * 2, std::min(w, h));
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

// Fills a rounded rectangle, with an optional 1 px border (pass the fill colour for none).
void roundedRect(HDC dc, const RECT &rect, int radius, COLORREF fill, COLORREF border)
{
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    roundedPath(path, rect, static_cast<float>(scale(radius)));
    Gdiplus::SolidBrush brush(gdiColor(fill));
    graphics.FillPath(&brush, &path);
    if (border != fill)
    {
        Gdiplus::Pen pen(gdiColor(border), static_cast<float>(std::max(1, scale(1))));
        graphics.DrawPath(&pen, &path);
    }
}

void ellipse(HDC dc, const RECT &rect, COLORREF fill)
{
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush brush(gdiColor(fill));
    graphics.FillEllipse(&brush, static_cast<float>(rect.left), static_cast<float>(rect.top),
                         static_cast<float>(rect.right - rect.left),
                         static_cast<float>(rect.bottom - rect.top));
}

void paintWindow(HDC target, const RECT &client)
{
    HDC dc = nullptr;
    HPAINTBUFFER buffer = BeginBufferedPaint(target, &client, BPBF_TOPDOWNDIB, nullptr, &dc);
    if (!buffer)
        dc = target;

    FillRect(dc, &client, backgroundBrush);
    for (const auto &card : cards)
        roundedRect(dc, scaled(card), 10, color::card, color::cardBorder);
    roundedRect(dc, scaled(dllField), 6, color::field, dllFocused ? color::focus : color::fieldBorder);

    if (buffer)
        EndBufferedPaint(buffer, TRUE);
}

const Placement *placementOf(HWND handle)
{
    for (const auto &item : layout)
        if (item.handle == handle)
            return &item;
    return nullptr;
}

// Segoe Fluent Icons / Segoe MDL2 Assets code points for the icon buttons.
const wchar_t *glyphOf(UINT id)
{
    switch (id)
    {
    case Save:
        return L"\xE74E";
    case Delete:
        return L"\xE74D";
    case Refresh:
        return L"\xE72C";
    case Browse:
        return L"\xE8B7";
    default:
        return nullptr;
    }
}

void drawButton(const DRAWITEMSTRUCT &draw)
{
    const Placement *item = placementOf(draw.hwndItem);
    COLORREF surface = item ? item->surface : color::card;
    bool pressed = (draw.itemState & ODS_SELECTED) != 0, isDisabled = (draw.itemState & ODS_DISABLED) != 0;
    bool hover = draw.hwndItem == hovered && !isDisabled;
    bool focused = (draw.itemState & ODS_FOCUS) && !(draw.itemState & ODS_NOFOCUSRECT);
    RECT rect = draw.rcItem;

    HBRUSH surfaceBrush = CreateSolidBrush(surface);
    FillRect(draw.hDC, &rect, surfaceBrush);
    DeleteObject(surfaceBrush);
    SetBkMode(draw.hDC, TRANSPARENT);
    auto caption = text(draw.hwndItem);

    if (draw.CtlID == Wait)
    {
        // Switch track on the left, caption to its right.
        int trackWidth = scale(36), trackHeight = scale(20);
        RECT track{rect.left, rect.top + (rect.bottom - rect.top - trackHeight) / 2, rect.left + trackWidth,
                   0};
        track.bottom = track.top + trackHeight;
        COLORREF fill = waitForProcess ? (isDisabled ? color::fieldBorder : color::accent)
                                       : (hover ? color::fieldHover : color::field);
        roundedRect(draw.hDC, track, 10, fill, waitForProcess ? fill : color::fieldBorder);
        int knob = scale(14), inset = scale(3);
        RECT dot{waitForProcess ? track.right - inset - knob : track.left + inset, track.top + inset, 0, 0};
        dot.right = dot.left + knob;
        dot.bottom = dot.top + knob;
        ellipse(draw.hDC, dot, waitForProcess ? RGB(255, 255, 255) : color::muted);
        if (focused)
        {
            RECT ring = track;
            InflateRect(&ring, scale(2), scale(2));
            Gdiplus::Graphics graphics(draw.hDC);
            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::GraphicsPath path;
            roundedPath(path, ring, static_cast<float>(scale(12)));
            Gdiplus::Pen pen(gdiColor(color::focus), static_cast<float>(scale(1)));
            graphics.DrawPath(&pen, &path);
        }
        RECT label{track.right + scale(12), rect.top, rect.right, rect.bottom};
        SelectObject(draw.hDC, fonts[static_cast<int>(Font::Body)]);
        SetTextColor(draw.hDC, isDisabled ? color::disabled : color::text);
        DrawTextW(draw.hDC, caption.c_str(), -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return;
    }

    bool primary = draw.CtlID == Inject;
    COLORREF fill, foreground;
    if (primary)
    {
        fill = pressed ? color::accentPressed : (hover ? color::accentHover : color::accent);
        foreground = RGB(255, 255, 255);
    }
    else
    {
        fill = pressed ? color::fieldBorder : (hover ? color::fieldHover : color::field);
        foreground = isDisabled ? color::disabled : color::text;
    }
    roundedRect(draw.hDC, rect, primary ? 8 : 6, fill,
                focused ? color::focus : (primary ? fill : color::fieldBorder));
    SelectObject(draw.hDC, fonts[static_cast<int>(item ? item->font : Font::Body)]);
    SetTextColor(draw.hDC, foreground);
    const wchar_t *glyph = glyphOf(draw.CtlID);
    DrawTextW(draw.hDC, glyph ? glyph : caption.c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void drawStatus(const DRAWITEMSTRUCT &draw)
{
    RECT rect = draw.rcItem;
    FillRect(draw.hDC, &rect, backgroundBrush);
    COLORREF dot = tone == Tone::Success ? color::success
                   : tone == Tone::Error ? color::error
                   : tone == Tone::Busy  ? color::focus
                                         : color::muted;
    int size = scale(8), top = rect.top + (lineHeight - size) / 2;
    ellipse(draw.hDC, {rect.left + scale(2), top, rect.left + scale(2) + size, top + size}, dot);

    RECT label{rect.left + scale(18), rect.top, rect.right, rect.bottom};
    SetBkMode(draw.hDC, TRANSPARENT);
    SelectObject(draw.hDC, fonts[static_cast<int>(Font::Body)]);
    SetTextColor(draw.hDC, tone == Tone::Neutral ? color::muted : color::text);
    DrawTextW(draw.hDC, text(draw.hwndItem).c_str(), -1, &label, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);
}

// Owner-drawn buttons repaint on hover.
LRESULT CALLBACK buttonProcedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    // WM_DRAWITEM paints every pixel, so skip the default erase to the system button colour.
    if (message == WM_ERASEBKGND)
        return 1;
    if (message == WM_MOUSEMOVE && hovered != hwnd)
    {
        if (hovered)
            InvalidateRect(hovered, nullptr, FALSE);
        hovered = hwnd;
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    else if (message == WM_MOUSELEAVE && hovered == hwnd)
    {
        hovered = nullptr;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    return DefSubclassProc(hwnd, message, wp, lp);
}

// Combo boxes keep their own edit and drop-down list, but their frame is painted here to
// match the DLL field: a rounded field with a chevron in place of the themed border.
LRESULT CALLBACK comboProcedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    if (message == WM_ERASEBKGND)
        return 1;
    if (message != WM_PAINT)
        return DefSubclassProc(hwnd, message, wp, lp);

    PAINTSTRUCT paint;
    HDC target = BeginPaint(hwnd, &paint);
    RECT client;
    GetClientRect(hwnd, &client);
    HDC dc = nullptr;
    HPAINTBUFFER buffer = BeginBufferedPaint(target, &client, BPBF_TOPDOWNDIB, nullptr, &dc);
    if (!buffer)
        dc = target;
    FillRect(dc, &client, cardBrush);
    HWND focused = GetFocus();
    bool hasFocus = focused == hwnd || GetParent(focused) == hwnd;
    bool enabled = IsWindowEnabled(hwnd) != FALSE;
    roundedRect(dc, client, 6, color::field, hasFocus ? color::focus : color::fieldBorder);

    RECT chevron{client.right - scale(30), client.top, client.right - scale(6), client.bottom};
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, fonts[static_cast<int>(Font::Chevron)]);
    SetTextColor(dc, enabled ? color::muted : color::disabled);
    DrawTextW(dc, L"\xE70D", -1, &chevron, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (buffer)
        EndBufferedPaint(buffer, TRUE);
    EndPaint(hwnd, &paint);
    return 0;
}

// Fonts and layout

bool fontInstalled(const wchar_t *face)
{
    LOGFONTW query{};
    query.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(query.lfFaceName, face, _TRUNCATE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(
        dc, &query,
        [](const LOGFONTW *, const TEXTMETRICW *, DWORD, LPARAM found) -> int {
            *reinterpret_cast<bool *>(found) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

void createFonts()
{
    for (HFONT &font : fonts)
        if (font)
            DeleteObject(font);

    // Segoe UI Variable ships with Windows 11; Windows 10 uses Segoe UI.
    static const bool variable = fontInstalled(L"Segoe UI Variable Text");
    static const bool fluent = fontInstalled(L"Segoe Fluent Icons");
    auto make = [](int size, int weight, const wchar_t *face) {
        return CreateFontW(-scale(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                           CLEARTYPE_QUALITY, 0, face);
    };
    fonts[static_cast<int>(Font::Body)] =
        make(15, FW_NORMAL, variable ? L"Segoe UI Variable Text" : L"Segoe UI");
    fonts[static_cast<int>(Font::Title)] =
        make(22, FW_SEMIBOLD, variable ? L"Segoe UI Variable Display" : L"Segoe UI");
    fonts[static_cast<int>(Font::Label)] =
        make(12, FW_SEMIBOLD, variable ? L"Segoe UI Variable Small" : L"Segoe UI");
    fonts[static_cast<int>(Font::Small)] =
        make(12, FW_NORMAL, variable ? L"Segoe UI Variable Small" : L"Segoe UI");
    const wchar_t *icons = fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    fonts[static_cast<int>(Font::Icon)] = make(16, FW_NORMAL, icons);
    fonts[static_cast<int>(Font::Chevron)] = make(10, FW_NORMAL, icons);

    HDC dc = GetDC(nullptr);
    HGDIOBJ previous = SelectObject(dc, fonts[static_cast<int>(Font::Body)]);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, previous);
    ReleaseDC(nullptr, dc);
    lineHeight = metrics.tmHeight;
}

// Sizes the closed combo box to one row, set through its selection field's item height.
void fitCombo(HWND combo)
{
    int target = scale(rowHeight), height = target - 6;
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), height);
        RECT rect;
        GetWindowRect(combo, &rect);
        height += target - (rect.bottom - rect.top);
    }
    // Place the edit exactly where the DLL field's edit sits, clear of the chevron.
    COMBOBOXINFO info{sizeof(info)};
    if (GetComboBoxInfo(combo, &info) && info.hwndItem)
    {
        RECT client;
        GetClientRect(combo, &client);
        int width = client.right - scale(10) - scale(32);
        SetWindowPos(info.hwndItem, nullptr, scale(10), (target - lineHeight) / 2, width, lineHeight,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        LRESULT margins = SendMessageW(controls[Dll], EM_GETMARGINS, 0, 0);
        SendMessageW(info.hwndItem, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, margins);
    }
}

bool isCombo(HWND handle)
{
    return handle == controls[Profiles] || handle == controls[Processes];
}

void applyLayout()
{
    for (const auto &item : layout)
    {
        RECT rect = scaled({item.x, item.y, item.width, item.height});
        if (item.handle == controls[Dll])
        {
            // The edit sits inside its painted field, vertically centred.
            RECT box = scaled(dllField);
            rect = {box.left + scale(10), box.top + (box.bottom - box.top - lineHeight) / 2,
                    box.right - scale(10), 0};
            rect.bottom = rect.top + lineHeight;
        }
        SendMessageW(item.handle, WM_SETFONT, reinterpret_cast<WPARAM>(fonts[static_cast<int>(item.font)]),
                     FALSE);
        if (isCombo(item.handle))
            rect.bottom = rect.top + scale(320);
        SetWindowPos(item.handle, nullptr, rect.left, rect.top, rect.right - rect.left,
                     rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // After the loop, so the DLL edit already has the font whose margins the combos copy.
    fitCombo(controls[Profiles]);
    fitCombo(controls[Processes]);
    InvalidateRect(window, nullptr, TRUE);
}

HWND control(int id, const wchar_t *cls, const wchar_t *caption, Box box, DWORD style, Font font,
             COLORREF surface, COLORREF foreground = color::text)
{
    bool button = !_wcsicmp(cls, L"BUTTON");
    if (button)
        style |= BS_OWNERDRAW;
    HWND item = CreateWindowExW(0, cls, caption, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, window,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    if (!item)
        throw std::runtime_error("Cannot create the window controls.");
    if (button)
        SetWindowSubclass(item, buttonProcedure, 0, 0);
    if (id >= Profiles && id < ControlEnd)
        controls[id] = item;
    layout.push_back({item, box.x, box.y, box.width, box.height, font, surface, foreground});
    return item;
}

void label(const wchar_t *caption, int y)
{
    control(0, L"STATIC", caption, {36, y, 300, 18}, SS_LEFT, Font::Label, color::card, color::muted);
}

// The window text is the tooltip, so screen readers announce it; the glyph is drawn from
// glyphOf.
void iconButton(int id, const wchar_t *tip, int x, int y)
{
    HWND item =
        control(id, L"BUTTON", tip, {x, y, rowHeight, rowHeight}, WS_TABSTOP, Font::Icon, color::card);
    TTTOOLINFOW info{sizeof(info)};
    info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    info.hwnd = window;
    info.uId = reinterpret_cast<UINT_PTR>(item);
    info.lpszText = const_cast<wchar_t *>(tip);
    SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

void darkCombo(HWND combo, const wchar_t *cue)
{
    SetWindowTheme(combo, L"DarkMode_CFD", nullptr);
    SetWindowSubclass(combo, comboProcedure, 0, 0);
    SendMessageW(combo, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(cue));
    COMBOBOXINFO info{sizeof(info)};
    if (GetComboBoxInfo(combo, &info))
        SetWindowTheme(info.hwndList, L"DarkMode_Explorer", nullptr);
}

// Profiles

void persist()
{
    app::saveConfig(config);
}

void fillProfiles()
{
    SendMessageW(controls[Profiles], CB_RESETCONTENT, 0, 0);
    for (const auto &profile : config.profiles)
        SendMessageW(controls[Profiles], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(profile.name.c_str()));
    SendMessageW(controls[Profiles], CB_SETCURSEL, config.selected, 0);
}

void setWait(bool value)
{
    waitForProcess = value;
    InvalidateRect(controls[Wait], nullptr, FALSE);
}

void showProfile()
{
    if (config.selected < 0)
        return;
    const auto &profile = config.profiles.at(config.selected);
    SetWindowTextW(controls[Processes], profile.process.c_str());
    SetWindowTextW(controls[Dll], profile.dll.c_str());
    setWait(profile.wait);
}

int findProfile(const std::wstring &name)
{
    for (size_t i = 0; i < config.profiles.size(); ++i)
        if (!_wcsicmp(config.profiles[i].name.c_str(), name.c_str()))
            return static_cast<int>(i);
    return -1;
}

// Saves the current process, DLL and wait setting under the name in the profile box:
// an existing name is updated, a new one is added.
void saveProfile()
{
    app::Profile profile{text(controls[Profiles]), targetName(), text(controls[Dll]), waitForProcess};
    if (profile.name.empty())
    {
        status(L"Type a profile name in the profile box, then save.", Tone::Error);
        return;
    }
    if (profile.process.empty() || profile.dll.empty())
    {
        status(L"Choose a process and a DLL before saving a profile.", Tone::Error);
        return;
    }

    int index = findProfile(profile.name);
    if (index >= 0)
        config.profiles[index] = profile;
    else
    {
        config.profiles.push_back(profile);
        index = static_cast<int>(config.profiles.size()) - 1;
    }
    config.selected = index;
    persist();
    fillProfiles();
    status(L"Saved profile " + profile.name + L".", Tone::Success);
}

void deleteProfile()
{
    int index = findProfile(text(controls[Profiles]));
    if (index < 0)
    {
        status(L"Choose a saved profile to delete.", Tone::Error);
        return;
    }
    std::wstring name = config.profiles[index].name;
    std::wstring question = L"Delete the profile " + name + L"?";
    if (MessageBoxW(window, question.c_str(), L"Delete profile", MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    config.profiles.erase(config.profiles.begin() + index);
    config.selected = -1;
    persist();
    fillProfiles();
    status(L"Deleted profile " + name + L".");
}

// Processes and injection

void refreshProcesses()
{
    auto previous = text(controls[Processes]);
    SendMessageW(controls[Processes], CB_RESETCONTENT, 0, 0);
    for (const auto &process : app::processes())
    {
        auto entry = process.name + L" (" + std::to_wstring(process.id) + L")";
        SendMessageW(controls[Processes], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.c_str()));
    }
    SetWindowTextW(controls[Processes], previous.c_str());
}

void setBusy(bool active)
{
    busy = active;
    for (int id = Profiles; id < Inject; ++id)
        if (controls[id])
            EnableWindow(controls[id], !active);
    SetWindowTextW(controls[Inject], active ? L"Cancel" : L"Inject");
    InvalidateRect(controls[Inject], nullptr, FALSE);
    DragAcceptFiles(window, !active);
}

Result loaded(const std::wstring &name, DWORD pid, const std::wstring &path)
{
    auto error = app::inject(pid, path);
    if (!error.empty())
        return {false, error};
    return {true, L"Loaded " + std::filesystem::path(path).filename().wstring() + L" into " + name + L" (" +
                      std::to_wstring(pid) + L")."};
}

// Runs on the worker thread. Never touches controls.
Result injectWorker(const std::wstring &name, DWORD pid, const std::wstring &path, bool wait)
{
    if (pid)
    {
        for (const auto &process : app::processes())
            if (process.id == pid && !_wcsicmp(process.name.c_str(), name.c_str()))
                return loaded(name, pid, path);
        return {false, L"Process " + std::to_wstring(pid) + L" is no longer running. Refresh the list."};
    }

    pid = app::findProcess(name);
    if (!pid && !wait)
        return {false, name + L" is not running. Start it, or turn on Wait for the process to start."};

    bool started = !pid;
    while (!pid && !cancel)
    {
        Sleep(250);
        pid = app::findProcess(name);
    }
    // Give a process that was just started time to initialise.
    if (started)
        for (int i = 0; i < 40 && !cancel; ++i)
            Sleep(250);
    if (cancel)
        return {false, L"Cancelled."};
    return loaded(name, pid, path);
}

void startInjection()
{
    if (busy)
    {
        cancel = true;
        status(L"Cancelling. If the DLL is already loading, it must finish first.", Tone::Busy);
        return;
    }

    std::wstring name;
    DWORD pid;
    parseTarget(text(controls[Processes]), name, pid);
    auto path = text(controls[Dll]);
    if (name.empty() || name.find_first_of(L"\\/\r\n") != std::wstring::npos)
    {
        status(L"Select a process, or type its executable name, for example game.exe.", Tone::Error);
        return;
    }
    app::Architecture architecture;
    auto error = app::validateDll(path, architecture);
    if (!error.empty())
    {
        status(error, Tone::Error);
        return;
    }

    bool wait = waitForProcess;
    cancel = false;
    setBusy(true);
    status(wait && !pid ? L"Waiting for " + name + L". Once it starts, the DLL loads after 10 seconds."
                        : L"Loading...",
           Tone::Busy);
    try
    {
        worker = std::thread([name, pid, path, wait] {
            auto result = std::make_unique<Result>();
            try
            {
                *result = injectWorker(name, pid, path, wait);
            }
            catch (const std::exception &e)
            {
                *result = {false, widen(e.what())};
            }
            if (PostMessageW(window, WM_APP, 0, reinterpret_cast<LPARAM>(result.get())))
                result.release();
        });
    }
    catch (...)
    {
        setBusy(false);
        throw;
    }
}

void browse()
{
    std::wstring path(32768, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFilter = L"DLL files (*.dll)\0*.dll\0All files\0*.*\0";
    dialog.lpstrFile = path.data();
    dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog))
        SetWindowTextW(controls[Dll], path.c_str());
    else if (CommDlgExtendedError())
        status(L"The file picker could not be opened.", Tone::Error);
}

// Window

void create()
{
    tooltip =
        CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0,
                        0, 0, 0, window, nullptr, nullptr, nullptr);
    SetWindowTheme(tooltip, L"DarkMode_Explorer", nullptr);

    control(0, L"STATIC", L"DLL Injector", {20, 16, 300, 32}, SS_LEFT, Font::Title, color::background);
    control(0, L"STATIC", L"v" APP_VERSION, {340, 26, 120, 18}, SS_RIGHT, Font::Small, color::background,
            color::muted);

    label(L"PROFILE", 72);
    control(Profiles, L"COMBOBOX", L"", {36, 96, 324, rowHeight},
            CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL, Font::Body, color::card);
    darkCombo(controls[Profiles], L"Profile name");
    iconButton(Save, L"Save profile", 368, 96);
    iconButton(Delete, L"Delete profile", 410, 96);

    label(L"TARGET PROCESS", 170);
    control(Processes, L"COMBOBOX", L"", {36, 194, 366, rowHeight},
            CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL, Font::Body, color::card);
    darkCombo(controls[Processes], L"Select or type a process name");
    iconButton(Refresh, L"Refresh process list", 410, 194);

    label(L"DLL", 244);
    control(Dll, L"EDIT", L"", dllField, WS_TABSTOP | ES_AUTOHSCROLL, Font::Body, color::field);
    SendMessageW(controls[Dll], EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"Choose a DLL or drop one here"));
    iconButton(Browse, L"Browse for a DLL", 410, 268);

    control(Wait, L"BUTTON", L"Wait for the process to start", {36, 318, 408, 24}, WS_TABSTOP, Font::Body,
            color::card);
    control(Inject, L"BUTTON", L"Inject", {20, 374, 440, 44}, WS_TABSTOP, Font::Body, color::background);
    control(Status, L"STATIC", L"Ready.", {20, 432, 440, 44}, SS_OWNERDRAW, Font::Body, color::background);

    applyLayout();
    refreshProcesses();
    try
    {
        config = app::loadConfig();
    }
    catch (const std::exception &e)
    {
        status(L"Saved profiles could not be read: " + widen(e.what()), Tone::Error);
    }
    fillProfiles();
    showProfile();
    DragAcceptFiles(window, TRUE);
}

void command(int id, int event)
{
    // While busy, Inject cancels and everything else is disabled.
    if (busy)
    {
        if (id == Inject)
            startInjection();
        return;
    }
    switch (id)
    {
    case Refresh:
        refreshProcesses();
        status(L"Process list refreshed.");
        break;
    case Processes:
        if (event == CBN_SETFOCUS || event == CBN_KILLFOCUS)
            InvalidateRect(controls[Processes], nullptr, FALSE);
        break;
    case Profiles:
        if (event == CBN_SETFOCUS || event == CBN_KILLFOCUS)
            InvalidateRect(controls[Profiles], nullptr, FALSE);
        if (event == CBN_SELCHANGE)
        {
            config.selected = static_cast<int>(SendMessageW(controls[Profiles], CB_GETCURSEL, 0, 0));
            showProfile();
            persist();
        }
        break;
    case Dll:
        if (event == EN_SETFOCUS || event == EN_KILLFOCUS)
        {
            dllFocused = event == EN_SETFOCUS;
            RECT field = scaled(dllField);
            InvalidateRect(window, &field, FALSE);
        }
        break;
    case Save:
        saveProfile();
        break;
    case Delete:
        deleteProfile();
        break;
    case Browse:
        browse();
        break;
    case Wait:
        setWait(!waitForProcess);
        break;
    case IDOK: // Enter
    case Inject:
        startInjection();
        break;
    }
}

void dropFile(HDROP drop)
{
    if (!busy && DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) == 1)
    {
        UINT length = DragQueryFileW(drop, 0, nullptr, 0);
        std::wstring path(length + 1, L'\0');
        DragQueryFileW(drop, 0, path.data(), length + 1);
        path.resize(length);
        SetWindowTextW(controls[Dll], path.c_str());
        status(L"DLL selected.");
    }
    else if (!busy)
        status(L"Drop one DLL at a time.", Tone::Error);
    DragFinish(drop);
}

LRESULT colorControl(UINT message, HDC dc, HWND handle)
{
    const Placement *item = placementOf(handle);
    // Edits and the parts of combo boxes are not in the layout; they use the field colours.
    COLORREF surface = color::field, foreground = color::text;
    if (item && message == WM_CTLCOLORSTATIC && handle != controls[Dll])
    {
        surface = item->surface;
        foreground = item->foreground;
    }
    if (!IsWindowEnabled(handle))
        foreground = color::disabled;
    SetTextColor(dc, foreground);
    SetBkColor(dc, surface);
    return reinterpret_cast<LRESULT>(surface == color::card         ? cardBrush
                                     : surface == color::background ? backgroundBrush
                                                                    : fieldBrush);
}

LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    try
    {
        switch (message)
        {
        case WM_CREATE:
            window = hwnd;
            create();
            return 0;
        case WM_COMMAND:
            command(LOWORD(wp), HIWORD(wp));
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(hwnd, &paint);
            RECT client;
            GetClientRect(hwnd, &client);
            paintWindow(dc, client);
            EndPaint(hwnd, &paint);
            return 0;
        }
        case WM_DRAWITEM: {
            auto draw = *reinterpret_cast<const DRAWITEMSTRUCT *>(lp);
            if (draw.CtlType != ODT_BUTTON && draw.CtlType != ODT_STATIC)
                break;
            // Draw off screen and copy the result in one step, so no partial frame shows.
            HDC buffered = nullptr;
            HPAINTBUFFER buffer =
                BeginBufferedPaint(draw.hDC, &draw.rcItem, BPBF_TOPDOWNDIB, nullptr, &buffered);
            if (buffer)
                draw.hDC = buffered;
            if (draw.CtlType == ODT_BUTTON)
                drawButton(draw);
            else
                drawStatus(draw);
            if (buffer)
                EndBufferedPaint(buffer, TRUE);
            return TRUE;
        }
        case WM_APP: {
            std::unique_ptr<Result> result(reinterpret_cast<Result *>(lp));
            if (worker.joinable())
                worker.join();
            setBusy(false);
            status(result->message, result->ok ? Tone::Success : Tone::Error);
            return 0;
        }
        case WM_DROPFILES:
            dropFile(reinterpret_cast<HDROP>(wp));
            return 0;
        case WM_DPICHANGED: {
            dpi = HIWORD(wp);
            createFonts();
            auto suggested = reinterpret_cast<const RECT *>(lp);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            applyLayout();
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            return colorControl(message, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp));
        case WM_CLOSE:
            if (busy)
            {
                cancel = true;
                status(L"Cancelling. If the DLL is already loading, wait for it to finish, then close.",
                       Tone::Busy);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
    }
    catch (const std::exception &e)
    {
        if (controls[Status])
            status(widen(e.what()), Tone::Error);
        else
            MessageBoxA(hwnd, e.what(), "DLL Injector", MB_ICONERROR);
        if (message == WM_CREATE)
            return -1;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

} // namespace

int app::runGui(HINSTANCE instance, int show)
{
    // Per-monitor DPI awareness comes from the manifest; start at the primary monitor's DPI
    // and rescale if the window opens elsewhere.
    dpi = GetDpiForSystem();
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES | ICC_TAB_CLASSES};
    InitCommonControlsEx(&common);
    Gdiplus::GdiplusStartupInput gdiplusInput;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr);
    BufferedPaintInit();
    createFonts();
    backgroundBrush = CreateSolidBrush(color::background);
    cardBrush = CreateSolidBrush(color::card);
    fieldBrush = CreateSolidBrush(color::field);

    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = L"DllInjectorWindow";
    cls.lpfnWndProc = procedure;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    cls.hbrBackground = backgroundBrush;
    RegisterClassW(&cls);

    RECT rect{0, 0, scale(clientWidth), scale(clientHeight)};
    AdjustWindowRectExForDpi(&rect, windowStyle, FALSE, 0, dpi);
    HWND hwnd =
        CreateWindowW(cls.lpszClassName, L"DLL Injector", windowStyle, CW_USEDEFAULT, CW_USEDEFAULT,
                      rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;

    UINT actual = GetDpiForWindow(hwnd);
    if (actual != dpi)
    {
        dpi = actual;
        createFonts();
        rect = {0, 0, scale(clientWidth), scale(clientHeight)};
        AdjustWindowRectExForDpi(&rect, windowStyle, FALSE, 0, dpi);
        SetWindowPos(hwnd, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        applyLayout();
    }

    // Windows versions without dark title bars ignore this.
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, dwmUseImmersiveDarkMode, &dark, sizeof(dark));
    ShowWindow(hwnd, show);

    MSG message{};
    int result;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0)
        if (!IsDialogMessageW(hwnd, &message))
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    if (worker.joinable())
        worker.join();

    for (HFONT font : fonts)
        DeleteObject(font);
    DeleteObject(backgroundBrush);
    DeleteObject(cardBrush);
    DeleteObject(fieldBrush);
    BufferedPaintUnInit();
    Gdiplus::GdiplusShutdown(gdiplusToken);
    return result < 0 ? 1 : static_cast<int>(message.wParam);
}
