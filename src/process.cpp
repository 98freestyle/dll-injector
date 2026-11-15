#include "core.h"
#include <algorithm>
#include <stdexcept>
#include <tlhelp32.h>
namespace app
{
std::vector<Process> processes()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot enumerate processes");
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    std::vector<Process> out;
    if (Process32FirstW(snap, &e))
        do
        {
            if (e.th32ProcessID)
                out.push_back({e.th32ProcessID, e.szExeFile});
        } while (Process32NextW(snap, &e));
    DWORD error = GetLastError();
    CloseHandle(snap);
    if (error != ERROR_NO_MORE_FILES)
        throw std::runtime_error("Process enumeration failed");
    std::sort(out.begin(), out.end(), [](const Process &a, const Process &b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}
DWORD findProcess(const std::wstring &name)
{
    for (const auto &p : processes())
        if (!_wcsicmp(p.name.c_str(), name.c_str()))
            return p.id;
    return 0;
}
} // namespace app
