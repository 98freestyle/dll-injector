#include "core.h"
#include <fstream>
namespace app
{
static std::wstring failure(const wchar_t *action)
{
    DWORD code = GetLastError();
    wchar_t *message = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<wchar_t *>(&message), 0, nullptr);
    std::wstring result = std::wstring(action) + L" (" + std::to_wstring(code) + L"): " +
                          (message ? message : L"Unknown error");
    if (message)
        LocalFree(message);
    return result;
}
std::wstring validateDll(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!in.read(reinterpret_cast<char *>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(dos)))
        return L"Choose a readable Windows DLL.";
    in.seekg(dos.e_lfanew);
    if (!in.read(reinterpret_cast<char *>(&nt), sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        !(nt.FileHeader.Characteristics & IMAGE_FILE_DLL) ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return L"Choose a valid x64 DLL.";
    return {};
}
std::wstring inject(DWORD pid, const std::filesystem::path &dll)
{
    auto path = std::filesystem::absolute(dll);
    auto error = validateDll(path);
    if (!error.empty())
        return error;
    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                  PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (!proc)
        return failure(L"Cannot open target process; check access permissions");
    USHORT machine = 0, native = 0;
    if (!IsWow64Process2(proc, &machine, &native) || machine != IMAGE_FILE_MACHINE_UNKNOWN ||
        native != IMAGE_FILE_MACHINE_AMD64)
    {
        CloseHandle(proc);
        return L"Target must be a native x64 process.";
    }
    auto value = path.wstring();
    SIZE_T size = (value.size() + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(proc, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
    {
        error = failure(L"VirtualAllocEx failed");
        CloseHandle(proc);
        return error;
    }
    bool loaderFinished = true;
    if (!WriteProcessMemory(proc, remote, value.c_str(), size, nullptr))
        error = failure(L"WriteProcessMemory failed");
    else
    {
        auto loader = reinterpret_cast<LPTHREAD_START_ROUTINE>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        HANDLE thread = loader ? CreateRemoteThread(proc, nullptr, 0, loader, remote, 0, nullptr) : nullptr;
        if (!thread)
            error = failure(L"CreateRemoteThread failed");
        else
        {
            if (WaitForSingleObject(thread, INFINITE) != WAIT_OBJECT_0)
            {
                error = failure(L"Loader wait failed");
                // Never release a path buffer a remote loader might still be using.
                loaderFinished = false;
            }
            else
            {
                DWORD result = 0;
                if (!GetExitCodeThread(thread, &result))
                    error = failure(L"Loader result failed");
                else if (!result)
                    error = L"LoadLibrary failed. Check DLL dependencies and compatibility.";
            }
            CloseHandle(thread);
        }
    }
    if (loaderFinished)
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);
    return error;
}
} // namespace app
