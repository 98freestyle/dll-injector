#include "core.h"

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

// The desktop interface: one fixed-size window built from standard controls with a dark
// theme. Waiting and injection run on a worker thread, which posts its result back as
// WM_APP; only the UI thread touches controls and the profile config.

namespace
{

// Control IDs. tests/gui-smoke.ps1 uses the numeric values.
enum ControlId
{
    Profiles = 100,
    Name,
    Add,
    Save,
    Delete,
    Processes,
    Refresh,
    Dll,
    Browse,
    Wait,
    Inject,
    Status,
    ControlEnd
};

// Window and control sizes in pixels at 96 DPI.
constexpr int windowWidth = 520, windowHeight = 588;
constexpr DWORD windowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

// Not defined by older Windows SDKs.
constexpr DWORD dwmUseImmersiveDarkMode = 20;

namespace color
{
constexpr COLORREF background = RGB(23, 26, 33);
constexpr COLORREF field = RGB(36, 41, 51);
constexpr COLORREF text = RGB(230, 234, 242);
constexpr COLORREF button = RGB(43, 50, 64);
constexpr COLORREF buttonPressed = RGB(58, 68, 86);
constexpr COLORREF buttonText = RGB(235, 240, 248);
constexpr COLORREF accent = RGB(105, 169, 255);
constexpr COLORREF accentPressed = RGB(73, 133, 222);
constexpr COLORREF accentText = RGB(15, 25, 42);
constexpr COLORREF disabledText = RGB(135, 143, 156);
} // namespace color

struct Placement
{
    HWND handle;
    int x, y, width, height;
    bool title;
};

HWND window;
HWND controls[ControlEnd]{};
std::vector<Placement> layout;
HFONT font, titleFont;
HBRUSH backgroundBrush, fieldBrush;
app::Config config;
std::thread worker;
std::atomic<bool> cancel{false};
bool busy = false;
UINT dpi = USER_DEFAULT_SCREEN_DPI;

int scale(int value)
{
    return MulDiv(value, dpi, USER_DEFAULT_SCREEN_DPI);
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

void status(const std::wstring &message)
{
    SetWindowTextW(controls[Status], message.c_str());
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

// Fonts and layout

void createFonts()
{
    if (font)
        DeleteObject(font);
    if (titleFont)
        DeleteObject(titleFont);
    font = CreateFontW(-scale(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, L"Segoe UI");
    titleFont = CreateFontW(-scale(28), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                            CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

void applyLayout()
{
    for (const auto &item : layout)
    {
        SetWindowPos(item.handle, nullptr, scale(item.x), scale(item.y), scale(item.width),
                     scale(item.height), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(item.handle, WM_SETFONT, reinterpret_cast<WPARAM>(item.title ? titleFont : font), TRUE);
    }
}

HWND control(int id, const wchar_t *cls, const wchar_t *label, int x, int y, int width, int height,
             DWORD style = 0, bool title = false)
{
    // Buttons other than the checkbox are drawn in WM_DRAWITEM.
    if (!_wcsicmp(cls, L"BUTTON") && id != Wait)
        style = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
    HWND item = CreateWindowExW(0, cls, label, WS_CHILD | WS_VISIBLE | style, scale(x), scale(y),
                                scale(width), scale(height), window,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    if (!item)
        throw std::runtime_error("Cannot create the window controls.");
    SendMessageW(item, WM_SETFONT, reinterpret_cast<WPARAM>(title ? titleFont : font), TRUE);
    SetWindowTheme(item, L"DarkMode_Explorer", nullptr);
    if (id >= Profiles && id < ControlEnd)
        controls[id] = item;
    layout.push_back({item, x, y, width, height, title});
    return item;
}

void label(const wchar_t *caption, int y)
{
    control(0, L"STATIC", caption, 24, y, 480, 22);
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

void showProfile()
{
    if (config.selected < 0)
        return;
    const auto &profile = config.profiles.at(config.selected);
    SetWindowTextW(controls[Name], profile.name.c_str());
    SetWindowTextW(controls[Processes], profile.process.c_str());
    SetWindowTextW(controls[Dll], profile.dll.c_str());
    SendMessageW(controls[Wait], BM_SETCHECK, profile.wait ? BST_CHECKED : BST_UNCHECKED, 0);
}

void saveProfile(bool add)
{
    app::Profile profile{text(controls[Name]), targetName(), text(controls[Dll]),
                         SendMessageW(controls[Wait], BM_GETCHECK, 0, 0) == BST_CHECKED};
    if (profile.name.empty() || profile.process.empty() || profile.dll.empty())
    {
        status(L"A profile needs a name, a process and a DLL path.");
        return;
    }
    if (!add && config.selected < 0)
    {
        status(L"Select a profile to edit, or choose Add.");
        return;
    }
    for (size_t i = 0; i < config.profiles.size(); ++i)
        if (!_wcsicmp(config.profiles[i].name.c_str(), profile.name.c_str()) &&
            (add || static_cast<int>(i) != config.selected))
        {
            status(L"A profile with this name already exists.");
            return;
        }

    if (add)
    {
        config.profiles.push_back(profile);
        config.selected = static_cast<int>(config.profiles.size()) - 1;
    }
    else
        config.profiles[config.selected] = profile;
    persist();
    fillProfiles();
    status(L"Profile saved.");
}

void deleteProfile()
{
    if (config.selected < 0 || MessageBoxW(window, L"Delete the selected profile?", L"Delete profile",
                                           MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    config.profiles.erase(config.profiles.begin() + config.selected);
    config.selected = config.profiles.empty() ? -1 : 0;
    persist();
    fillProfiles();
    showProfile();
    status(L"Profile deleted.");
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
    for (int id = Profiles; id < Status; ++id)
        EnableWindow(controls[id], !active);
    EnableWindow(controls[Inject], TRUE);
    SetWindowTextW(controls[Inject], active ? L"Cancel waiting" : L"Inject DLL");
    DragAcceptFiles(window, !active);
}

// Runs on the worker thread. Never touches controls.
std::wstring injectWorker(const std::wstring &name, DWORD pid, const std::wstring &path, bool wait)
{
    if (pid)
    {
        for (const auto &process : app::processes())
            if (process.id == pid && !_wcsicmp(process.name.c_str(), name.c_str()))
            {
                auto error = app::inject(pid, path);
                return error.empty() ? L"DLL loaded into " + name + L" (" + std::to_wstring(pid) + L")."
                                     : error;
            }
        return L"Process " + std::to_wstring(pid) + L" is no longer running. Refresh the list.";
    }

    pid = app::findProcess(name);
    if (!pid && !wait)
        return name + L" is not running. Refresh the list or enable Wait for process.";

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
        return L"Waiting cancelled.";

    auto error = app::inject(pid, path);
    return error.empty() ? L"DLL loaded into " + name + L" (" + std::to_wstring(pid) + L")." : error;
}

void startInjection()
{
    if (busy)
    {
        cancel = true;
        status(L"Cancelling. If the DLL is already loading, it must finish first.");
        return;
    }

    std::wstring name;
    DWORD pid;
    parseTarget(text(controls[Processes]), name, pid);
    auto path = text(controls[Dll]);
    if (name.empty() || name.find_first_of(L"\\/\r\n") != std::wstring::npos)
    {
        status(L"Select a process, or type its executable name, for example game.exe.");
        return;
    }
    app::Architecture architecture;
    auto error = app::validateDll(path, architecture);
    if (!error.empty())
    {
        status(error);
        return;
    }

    bool wait = SendMessageW(controls[Wait], BM_GETCHECK, 0, 0) == BST_CHECKED;
    cancel = false;
    setBusy(true);
    status(wait && !pid ? L"Waiting for " + name + L". A process that starts gets 10 seconds to initialise."
                        : L"Loading DLL...");
    try
    {
        worker = std::thread([name, pid, path, wait] {
            auto result = std::make_unique<std::wstring>();
            try
            {
                *result = injectWorker(name, pid, path, wait);
            }
            catch (const std::exception &e)
            {
                *result = widen(e.what());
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
        status(L"The file picker could not be opened.");
}

// Window

void create()
{
    control(0, L"STATIC", L"DLL Injector", 24, 20, 480, 34, 0, true);
    control(0, L"STATIC", L"32-bit and 64-bit processes  /  Windows 10 and 11", 24, 57, 480, 22);

    label(L"SAVED PROFILE", 98);
    control(Profiles, L"COMBOBOX", L"", 24, 124, 328, 200, CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL);
    control(Delete, L"BUTTON", L"Delete", 364, 124, 132, 30, WS_TABSTOP);
    control(Name, L"EDIT", L"", 24, 166, 240, 30, WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER);
    SendMessageW(controls[Name], EM_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"Profile name"));
    control(Add, L"BUTTON", L"Add", 276, 166, 100, 30, WS_TABSTOP);
    control(Save, L"BUTTON", L"Save edits", 388, 166, 108, 30, WS_TABSTOP);

    label(L"TARGET PROCESS", 220);
    control(Processes, L"COMBOBOX", L"", 24, 246, 340, 260,
            CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL);
    control(Refresh, L"BUTTON", L"Refresh", 376, 246, 120, 30, WS_TABSTOP);

    label(L"DLL FILE", 300);
    control(Dll, L"EDIT", L"", 24, 326, 340, 30, WS_TABSTOP | ES_AUTOHSCROLL | WS_BORDER);
    control(Browse, L"BUTTON", L"Browse...", 376, 326, 120, 30, WS_TABSTOP);

    control(Wait, L"BUTTON", L"Wait for process", 24, 378, 472, 28, BS_AUTOCHECKBOX | WS_TABSTOP);
    control(Inject, L"BUTTON", L"Inject DLL", 24, 426, 472, 48, BS_DEFPUSHBUTTON | WS_TABSTOP);
    control(Status, L"STATIC", L"Ready. Select a process and a DLL, or drop a DLL here.", 24, 496, 472, 76);

    refreshProcesses();
    try
    {
        config = app::loadConfig();
    }
    catch (const std::exception &e)
    {
        status(L"Saved profiles could not be read: " + widen(e.what()));
    }
    fillProfiles();
    showProfile();
    DragAcceptFiles(window, TRUE);
}

void command(int id, int event)
{
    // While busy, the Inject button cancels and everything else is disabled.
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
    case Profiles:
        if (event == CBN_SELCHANGE)
        {
            config.selected = static_cast<int>(SendMessageW(controls[Profiles], CB_GETCURSEL, 0, 0));
            showProfile();
            persist();
        }
        break;
    case Add:
    case Save:
        saveProfile(id == Add);
        break;
    case Delete:
        deleteProfile();
        break;
    case Browse:
        browse();
        break;
    case Inject:
        startInjection();
        break;
    }
}

void drawButton(const DRAWITEMSTRUCT &draw)
{
    bool accent = draw.CtlID == Inject, pressed = (draw.itemState & ODS_SELECTED) != 0;
    COLORREF fill = accent ? (pressed ? color::accentPressed : color::accent)
                           : (pressed ? color::buttonPressed : color::button);
    HBRUSH brush = CreateSolidBrush(fill);
    FillRect(draw.hDC, &draw.rcItem, brush);
    DeleteObject(brush);

    SetBkMode(draw.hDC, TRANSPARENT);
    SetTextColor(draw.hDC, (draw.itemState & ODS_DISABLED) ? color::disabledText
                           : accent                        ? color::accentText
                                                           : color::buttonText);
    SelectObject(draw.hDC, font);
    RECT rect = draw.rcItem;
    DrawTextW(draw.hDC, text(draw.hwndItem).c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (draw.itemState & ODS_FOCUS)
    {
        InflateRect(&rect, -scale(4), -scale(4));
        DrawFocusRect(draw.hDC, &rect);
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
        status(L"Drop one DLL at a time.");
    DragFinish(drop);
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
        case WM_DRAWITEM: {
            auto draw = reinterpret_cast<const DRAWITEMSTRUCT *>(lp);
            if (draw->CtlType != ODT_BUTTON)
                break;
            drawButton(*draw);
            return TRUE;
        }
        case WM_APP: {
            std::unique_ptr<std::wstring> result(reinterpret_cast<std::wstring *>(lp));
            if (worker.joinable())
                worker.join();
            setBusy(false);
            status(*result);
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
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wp);
            bool surface = message == WM_CTLCOLORSTATIC || message == WM_CTLCOLORBTN;
            SetTextColor(dc, color::text);
            SetBkColor(dc, surface ? color::background : color::field);
            return reinterpret_cast<LRESULT>(surface ? backgroundBrush : fieldBrush);
        }
        case WM_CLOSE:
            if (busy)
            {
                cancel = true;
                status(L"Cancelling. If the DLL is already loading, wait for it to finish, then close.");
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
            status(widen(e.what()));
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
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);
    createFonts();
    backgroundBrush = CreateSolidBrush(color::background);
    fieldBrush = CreateSolidBrush(color::field);

    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = L"DllInjectorWindow";
    cls.lpfnWndProc = procedure;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    cls.hbrBackground = backgroundBrush;
    RegisterClassW(&cls);

    RECT rect{0, 0, scale(windowWidth), scale(windowHeight)};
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
        rect = {0, 0, scale(windowWidth), scale(windowHeight)};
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

    DeleteObject(font);
    DeleteObject(titleFont);
    DeleteObject(backgroundBrush);
    DeleteObject(fieldBrush);
    return result < 0 ? 1 : static_cast<int>(message.wParam);
}
