#include "core.h"

#include <cerrno>
#include <cwchar>
#include <iostream>

namespace
{

constexpr int exitSuccess = 0;
constexpr int exitFailure = 1;
constexpr int exitUsage = 2;

const wchar_t usage[] = LR"(Usage: dll-injector.exe [options] <process.exe> <file.dll>
       dll-injector.exe [options] --pid <id> <file.dll>

Loads a DLL into a running process. Without arguments, the desktop interface opens.

Options:
  --pid <id>         Target a process by ID instead of by executable name.
  --no-wait          Fail if the process is not running instead of waiting for it.
  --timeout <s>      Stop waiting for the process after this many seconds.
  --delay <s>        Seconds a process that was waited for gets to start up (default 10).
  -h, --help         Show this help.

Exit codes: 0 loaded, 1 failed, 2 invalid arguments.
)";

// Parses a whole non-negative number. Returns false for anything else.
bool parseNumber(const wchar_t *text, unsigned long &value)
{
    if (!*text || *text == L'-' || *text == L'+')
        return false;
    wchar_t *end = nullptr;
    errno = 0;
    value = std::wcstoul(text, &end, 10);
    return !*end && errno == 0;
}

int usageError(const std::wstring &message)
{
    std::wcerr << message << L"\n\n" << usage;
    return exitUsage;
}

} // namespace

int app::runCli(int argc, wchar_t *argv[])
{
    unsigned long pid = 0, timeout = 0, delay = 10;
    bool hasPid = false, wait = true, hasTimeout = false;
    std::vector<std::wstring> positional;

    for (int i = 1; i < argc; ++i)
    {
        std::wstring arg = argv[i];
        auto number = [&](unsigned long &value) { return i + 1 < argc && parseNumber(argv[++i], value); };
        if (arg == L"-h" || arg == L"--help")
        {
            std::wcout << usage;
            return exitSuccess;
        }
        else if (arg == L"--pid")
        {
            if (!number(pid) || !pid)
                return usageError(L"--pid needs a process ID.");
            hasPid = true;
        }
        else if (arg == L"--no-wait")
            wait = false;
        else if (arg == L"--timeout")
        {
            if (!number(timeout))
                return usageError(L"--timeout needs a number of seconds.");
            hasTimeout = true;
        }
        else if (arg == L"--delay")
        {
            if (!number(delay))
                return usageError(L"--delay needs a number of seconds.");
        }
        else if (arg.size() > 1 && arg[0] == L'-')
            return usageError(L"Unknown option: " + arg);
        else
            positional.push_back(arg);
    }
    if (positional.size() != (hasPid ? 1u : 2u))
        return usageError(hasPid ? L"Give the DLL path after --pid <id>."
                                 : L"Give a process name and a DLL path.");

    try
    {
        auto path = std::filesystem::absolute(positional.back());
        Architecture architecture;
        auto error = validateDll(path, architecture);
        if (!error.empty())
        {
            std::wcerr << error << L'\n';
            return exitFailure;
        }

        DWORD target = static_cast<DWORD>(pid);
        if (!hasPid)
        {
            const std::wstring &name = positional.front();
            target = findProcess(name);
            if (!target)
            {
                if (!wait)
                {
                    std::wcerr << name << L" is not running.\n";
                    return exitFailure;
                }
                std::wcout << L"Waiting for " << name << L"... (Ctrl+C to cancel)" << std::endl;
                ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeout) * 1000;
                while (!(target = findProcess(name)))
                {
                    if (hasTimeout && GetTickCount64() >= deadline)
                    {
                        std::wcerr << L"Timed out waiting for " << name << L".\n";
                        return exitFailure;
                    }
                    Sleep(250);
                }
                Sleep(static_cast<DWORD>(delay) * 1000);
            }
        }

        error = inject(target, path);
        if (!error.empty())
        {
            std::wcerr << error << L'\n';
            return exitFailure;
        }
        std::wcout << L"Loaded " << path.filename().wstring() << L" into process " << target << L".\n";
        return exitSuccess;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << '\n';
        return exitFailure;
    }
}
