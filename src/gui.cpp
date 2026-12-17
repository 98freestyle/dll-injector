#include "core.h"
#include <atomic>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <memory>
#include <shellapi.h>
#include <thread>
#include <uxtheme.h>

namespace
{
enum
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
    Status
};
HWND window, controls[120]{};
HFONT font, titleFont;
HBRUSH background, field;
app::Config config;
std::thread worker;
std::atomic<bool> cancel{false};
bool busy = false;
int dpi = 96;
int scale(int value)
{
    return MulDiv(value, dpi, 96);
}
std::wstring text(HWND h)
{
    int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}
void status(const std::wstring &s)
{
    SetWindowTextW(controls[Status], s.c_str());
}
void persist()
{
    app::saveConfig(config);
}
void profileList()
{
    SendMessageW(controls[Profiles], CB_RESETCONTENT, 0, 0);
    for (auto &p : config.profiles)
        SendMessageW(controls[Profiles], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.name.c_str()));
    SendMessageW(controls[Profiles], CB_SETCURSEL, config.selected, 0);
}
void selectProfile()
{
    if (config.selected < 0)
        return;
    auto &p = config.profiles.at(config.selected);
    SetWindowTextW(controls[Name], p.name.c_str());
    SetWindowTextW(controls[Processes], p.process.c_str());
    SetWindowTextW(controls[Dll], p.dll.c_str());
    SendMessageW(controls[Wait], BM_SETCHECK, p.wait ? BST_CHECKED : BST_UNCHECKED, 0);
}
void refresh()
{
    auto previous = text(controls[Processes]);
    auto list = app::processes();
    SendMessageW(controls[Processes], CB_RESETCONTENT, 0, 0);
    std::wstring last;
    for (auto &p : list)
        if (p.name != last)
        {
            SendMessageW(controls[Processes], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.name.c_str()));
            last = p.name;
        }
    SetWindowTextW(controls[Processes], previous.c_str());
}
void enable(bool active)
{
    for (int id = Profiles; id < Status; ++id)
        EnableWindow(controls[id], active);
    EnableWindow(controls[Inject], TRUE);
    SetWindowTextW(controls[Inject], active ? L"Inject DLL" : L"Cancel waiting");
    DragAcceptFiles(window, active);
}
void start()
{
    if (busy)
    {
        cancel = true;
        status(L"Cancellation requested. An active loader must finish before closing.");
        return;
    }
    auto process = text(controls[Processes]);
    auto path = text(controls[Dll]);
    if (process.empty() || process.find_first_of(L"\\/\r\n") != std::wstring::npos)
    {
        status(L"Enter a process executable name, for example: sample.exe");
        return;
    }
    auto error = app::validateDll(path);
    if (!error.empty())
    {
        status(error);
        return;
    }
    bool wait = SendMessageW(controls[Wait], BM_GETCHECK, 0, 0) == BST_CHECKED;
    cancel = false;
    busy = true;
    enable(false);
    status(L"Finding target process...");
    try
    {
        worker = std::thread([process, path, wait] {
            auto result = std::make_unique<std::wstring>();
            try
            {
                DWORD pid = app::findProcess(process);
                bool delayed = !pid;
                if (!pid && !wait)
                    *result = L"Process is not running. Refresh or enable Wait for Process.";
                else
                {
                    while (!pid && !cancel)
                    {
                        Sleep(250);
                        pid = app::findProcess(process);
                    }
                    if (delayed && pid)
                        for (int i = 0; i < 40 && !cancel; ++i)
                            Sleep(250);
                    if (cancel)
                        *result = L"Waiting cancelled.";
                    else
                    {
                        *result = app::inject(pid, path);
                        if (result->empty())
                            *result = L"DLL loaded successfully into PID " + std::to_wstring(pid) + L".";
                    }
                }
            }
            catch (const std::exception &)
            {
                *result = L"Operation failed. Check the file path and process availability.";
            }
            if (PostMessageW(window, WM_APP, 0, reinterpret_cast<LPARAM>(result.get())))
                result.release();
        });
        status(wait ? L"Waiting for target; newly started processes get 10 seconds to initialise."
                    : L"Loading DLL...");
    }
    catch (...)
    {
        busy = false;
        enable(true);
        throw;
    }
}
HWND control(int id, const wchar_t *cls, const wchar_t *label, int x, int y, int w, int h, DWORD style = 0)
{
    if (!_wcsicmp(cls, L"BUTTON") && id != Wait)
        style = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
    HWND item =
        CreateWindowExW(0, cls, label, WS_CHILD | WS_VISIBLE | style, scale(x), scale(y), scale(w), scale(h),
                        window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    if (!item)
        throw std::runtime_error("Cannot create window control");
    SendMessageW(item, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SetWindowTheme(item, L"DarkMode_Explorer", nullptr);
    if (id >= Profiles && id <= Status)
        controls[id] = item;
    return item;
}
void label(const wchar_t *s, int y)
{
    control(0, L"STATIC", s, 24, y, 480, 22);
}
void create()
{
    auto heading = control(0, L"STATIC", L"DLL Injector", 24, 20, 480, 34);
    SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(titleFont), TRUE);
    control(0, L"STATIC", (std::wstring(L"Native ") + app::architecture() + L"  /  Windows 10 & 11").c_str(), 24, 57, 480, 22);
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
    control(Wait, L"BUTTON", L"Wait for Process", 24, 378, 472, 28, BS_AUTOCHECKBOX | WS_TABSTOP);
    control(Inject, L"BUTTON", L"Inject DLL", 24, 426, 472, 48, BS_DEFPUSHBUTTON | WS_TABSTOP);
    control(Status, L"STATIC", L"Ready. Select a process and drop a DLL here.", 24, 496, 472, 76);
    refresh();
    config = app::loadConfig();
    profileList();
    selectProfile();
    DragAcceptFiles(window, TRUE);
}
void command(int id, int event)
{
    if (busy)
    {
        if (id == Inject)
            start();
        return;
    }
    switch (id)
    {
    case Refresh:
        refresh();
        status(L"Process list refreshed.");
        break;
    case Profiles:
        if (event == CBN_SELCHANGE)
        {
            config.selected = static_cast<int>(SendMessageW(controls[Profiles], CB_GETCURSEL, 0, 0));
            selectProfile();
            persist();
        }
        break;
    case Add:
    case Save: {
        app::Profile p{text(controls[Name]), text(controls[Processes]), text(controls[Dll]),
                       SendMessageW(controls[Wait], BM_GETCHECK, 0, 0) == BST_CHECKED};
        if (p.name.empty() || p.process.empty() || p.dll.empty())
        {
            status(L"A profile needs a name, process and DLL path.");
            break;
        }
        if (id == Save && config.selected < 0)
        {
            status(L"Select a profile to edit, or choose Add.");
            break;
        }
        for (size_t i = 0; i < config.profiles.size(); ++i)
            if (!_wcsicmp(config.profiles[i].name.c_str(), p.name.c_str()) &&
                (id == Add || static_cast<int>(i) != config.selected))
            {
                status(L"Use a unique profile name.");
                return;
            }
        if (id == Add)
        {
            config.profiles.push_back(p);
            config.selected = static_cast<int>(config.profiles.size()) - 1;
        }
        else
            config.profiles[config.selected] = p;
        persist();
        profileList();
        status(L"Profile saved.");
        break;
    }
    case Delete:
        if (config.selected >= 0 && MessageBoxW(window, L"Delete the selected profile?", L"Delete profile",
                                                MB_YESNO | MB_ICONQUESTION) == IDYES)
        {
            config.profiles.erase(config.profiles.begin() + config.selected);
            config.selected = config.profiles.empty() ? -1 : 0;
            persist();
            profileList();
            selectProfile();
            status(L"Profile deleted.");
        }
        break;
    case Browse: {
        wchar_t path[32768]{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = window;
        dialog.lpstrFilter = L"Windows DLL (*.dll)\0*.dll\0All files\0*.*\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = 32768;
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&dialog))
            SetWindowTextW(controls[Dll], path);
        else if (CommDlgExtendedError())
            status(L"The file picker could not be opened.");
        break;
    }
    case Inject:
        start();
        break;
    }
}
LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    try
    {
        switch (msg)
        {
        case WM_CREATE:
            window = hwnd;
            create();
            return 0;
        case WM_COMMAND:
            command(LOWORD(wp), HIWORD(wp));
            return 0;
        case WM_DRAWITEM: {
            auto draw = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
            if (draw->CtlType != ODT_BUTTON)
                break;
            bool accent = draw->CtlID == Inject, disabled = (draw->itemState & ODS_DISABLED) != 0;
            COLORREF color = accent ? RGB(105, 169, 255) : RGB(43, 50, 64);
            if (draw->itemState & ODS_SELECTED)
                color = accent ? RGB(73, 133, 222) : RGB(58, 68, 86);
            HBRUSH brush = CreateSolidBrush(color);
            FillRect(draw->hDC, &draw->rcItem, brush);
            DeleteObject(brush);
            SetBkMode(draw->hDC, TRANSPARENT);
            SetTextColor(draw->hDC,
                         disabled ? RGB(135, 143, 156) : (accent ? RGB(15, 25, 42) : RGB(235, 240, 248)));
            SelectObject(draw->hDC, font);
            auto caption = text(draw->hwndItem);
            DrawTextW(draw->hDC, caption.c_str(), -1, &draw->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (draw->itemState & ODS_FOCUS)
            {
                RECT focus = draw->rcItem;
                InflateRect(&focus, -4, -4);
                DrawFocusRect(draw->hDC, &focus);
            }
            return TRUE;
        }
        case WM_APP: {
            std::unique_ptr<std::wstring> result(reinterpret_cast<std::wstring *>(lp));
            if (worker.joinable())
                worker.join();
            busy = false;
            enable(true);
            status(*result);
            return 0;
        }
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wp);
            if (!busy && DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) == 1)
            {
                UINT length = DragQueryFileW(drop, 0, nullptr, 0);
                std::wstring path(length + 1, L'\0');
                DragQueryFileW(drop, 0, path.data(), length + 1);
                SetWindowTextW(controls[Dll], path.c_str());
                status(L"DLL selected. Ready to inject.");
            }
            else
                status(L"Drop one DLL file at a time.");
            DragFinish(drop);
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(230, 234, 242));
            bool surface = msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORBTN;
            SetBkColor(dc, surface ? RGB(23, 26, 33) : RGB(36, 41, 51));
            return reinterpret_cast<LRESULT>(surface ? background : field);
        }
        case WM_CLOSE:
            if (busy)
            {
                cancel = true;
                status(L"Cancelling wait. If loading has begun, wait for the loader to finish, then close.");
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
        {
            std::string narrow = e.what();
            status(std::wstring(narrow.begin(), narrow.end()));
        }
        else
            MessageBoxA(hwnd, e.what(), "DLL Injector", MB_ICONERROR);
        if (msg == WM_CREATE)
            return -1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace
int app::runGui(HINSTANCE instance, int show)
{
    SetProcessDPIAware();
    dpi = GetDpiForSystem();
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);
    font = CreateFontW(-scale(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, L"Segoe UI");
    titleFont = CreateFontW(-scale(28), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0,
                            CLEARTYPE_QUALITY, 0, L"Segoe UI");
    background = CreateSolidBrush(RGB(23, 26, 33));
    field = CreateSolidBrush(RGB(36, 41, 51));
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = L"DllInjectorWindow";
    cls.lpfnWndProc = procedure;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    cls.hbrBackground = background;
    RegisterClassW(&cls);
    RECT rect{0, 0, scale(520), scale(588)};
    AdjustWindowRect(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    HWND hwnd =
        CreateWindowW(cls.lpszClassName, L"DLL Injector",
                      WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT,
                      rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;
    // Unsupported Windows builds simply retain their system title-bar appearance.
    BOOL darkTitle = TRUE;
    DwmSetWindowAttribute(hwnd, 20, &darkTitle, sizeof(darkTitle));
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
    DeleteObject(background);
    DeleteObject(field);
    return result < 0 ? 1 : static_cast<int>(message.wParam);
}
