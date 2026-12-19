#include "core.h"

#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <shellapi.h>

namespace
{
// Preserve redirected pipes/files, while attaching ordinary CLI runs to their terminal.
void connectOutput(DWORD kind, FILE *stream)
{
    HANDLE output = GetStdHandle(kind);
    if (!output || output == INVALID_HANDLE_VALUE || GetFileType(output) == FILE_TYPE_UNKNOWN)
        return;
    HANDLE copy = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), output, GetCurrentProcess(), &copy, 0, FALSE,
                         DUPLICATE_SAME_ACCESS))
        return;
    int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(copy), _O_TEXT);
    if (descriptor < 0)
    {
        CloseHandle(copy);
        return;
    }
    _dup2(descriptor, _fileno(stream));
    _close(descriptor);
}
} // namespace

// One executable serves both front ends: no arguments opens the desktop interface, any
// arguments run the command line, attached to the calling terminal.
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return 1;
    if (argc == 1)
    {
        LocalFree(argv);
        return app::runGui(instance, show);
    }

    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE), error = GetStdHandle(STD_ERROR_HANDLE);
    bool redirectedOut = output && output != INVALID_HANDLE_VALUE && GetFileType(output) != FILE_TYPE_UNKNOWN;
    bool redirectedErr = error && error != INVALID_HANDLE_VALUE && GetFileType(error) != FILE_TYPE_UNKNOWN;
    if (!AttachConsole(ATTACH_PARENT_PROCESS) && GetLastError() != ERROR_ACCESS_DENIED)
        AllocConsole();
    if (redirectedOut)
        SetStdHandle(STD_OUTPUT_HANDLE, output);
    if (redirectedErr)
        SetStdHandle(STD_ERROR_HANDLE, error);
    connectOutput(STD_OUTPUT_HANDLE, stdout);
    connectOutput(STD_ERROR_HANDLE, stderr);
    std::wcout.clear();
    std::wcerr.clear();
    std::cerr.clear();
    int result = app::runCli(argc, argv);
    std::wcout.flush();
    std::wcerr.flush();
    std::cerr.flush();
    LocalFree(argv);
    return result;
}
