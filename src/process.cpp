#include "core.h"

#include <algorithm>
#include <stdexcept>
#include <tlhelp32.h>

namespace app
{

std::vector<Process> processes()
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot list running processes.");

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::vector<Process> result;
    if (Process32FirstW(snapshot, &entry))
        do
        {
            // Skip the System Idle Process.
            if (entry.th32ProcessID)
                result.push_back({entry.th32ProcessID, entry.szExeFile});
        } while (Process32NextW(snapshot, &entry));
    DWORD error = GetLastError();
    CloseHandle(snapshot);
    if (error != ERROR_NO_MORE_FILES)
        throw std::runtime_error("Cannot list running processes.");

    std::sort(result.begin(), result.end(), [](const Process &a, const Process &b) {
        int order = _wcsicmp(a.name.c_str(), b.name.c_str());
        return order ? order < 0 : a.id < b.id;
    });
    return result;
}

DWORD findProcess(const std::wstring &name)
{
    for (const auto &process : processes())
        if (!_wcsicmp(process.name.c_str(), name.c_str()))
            return process.id;
    return 0;
}

} // namespace app
