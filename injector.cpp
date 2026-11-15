#include "core.h"
#include <iostream>
int wmain(int argc, wchar_t *argv[])
{
    if (argc != 3)
    {
        std::wcout << L"Usage: injector.exe <process.exe> <path\\to\\file.dll>\n";
        return 1;
    }
    try
    {
        auto path = std::filesystem::absolute(argv[2]);
        auto error = app::validateDll(path);
        if (!error.empty())
        {
            std::wcerr << error << L'\n';
            return 1;
        }
        DWORD pid = app::findProcess(argv[1]);
        if (!pid)
        {
            std::wcout << L"Waiting for " << argv[1] << L"... (Ctrl+C to cancel)\n";
            while (!(pid = app::findProcess(argv[1])))
                Sleep(500);
            Sleep(10000);
        }
        error = app::inject(pid, path);
        if (!error.empty())
        {
            std::wcerr << error << L'\n';
            return 1;
        }
        std::wcout << L"Injected " << path.filename().wstring() << L" into PID " << pid << L'\n';
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
