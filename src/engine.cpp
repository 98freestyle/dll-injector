#include "core.h"

#include <cstring>
#include <fstream>
#include <psapi.h>

// Injection uses LoadLibraryW on a remote thread. For a 64-bit target the injector's own
// LoadLibraryW address is valid, since system DLLs share their base across processes. A
// 32-bit (WOW64) target has its own 32-bit kernel32, so its LoadLibraryW is found by
// reading that module's export table from the target's memory.

namespace app
{

namespace
{

std::wstring systemError(const wchar_t *action, DWORD code = GetLastError())
{
    wchar_t *message = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<wchar_t *>(&message), 0, nullptr);
    std::wstring result = std::wstring(action) + L" (error " + std::to_wstring(code) + L"): ";
    if (message)
    {
        result += message;
        LocalFree(message);
        while (!result.empty() && (result.back() == L'\n' || result.back() == L'\r'))
            result.pop_back();
    }
    else
        result += L"Unknown error.";
    return result;
}

class Handle
{
  public:
    explicit Handle(HANDLE handle = nullptr) : handle_(handle) {}
    ~Handle()
    {
        if (handle_)
            CloseHandle(handle_);
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    HANDLE get() const
    {
        return handle_;
    }
    explicit operator bool() const
    {
        return handle_ != nullptr;
    }

  private:
    HANDLE handle_;
};

Architecture targetArchitecture(HANDLE process)
{
    USHORT machine = 0, native = 0;
    if (!IsWow64Process2(process, &machine, &native))
        return Architecture::Unknown;
    if (machine == IMAGE_FILE_MACHINE_I386)
        return Architecture::X86;
    if (machine == IMAGE_FILE_MACHINE_UNKNOWN && native == IMAGE_FILE_MACHINE_AMD64)
        return Architecture::X64;
    return Architecture::Unknown;
}

// Modules of the target in the given view (LIST_MODULES_32BIT or LIST_MODULES_64BIT).
std::vector<HMODULE> remoteModules(HANDLE process, DWORD filter)
{
    std::vector<HMODULE> modules(256);
    for (;;)
    {
        DWORD needed = 0;
        DWORD bytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        if (!EnumProcessModulesEx(process, modules.data(), bytes, &needed, filter))
            return {};
        if (needed <= bytes)
        {
            modules.resize(needed / sizeof(HMODULE));
            return modules;
        }
        modules.resize(needed / sizeof(HMODULE));
    }
}

HMODULE findRemoteModule(HANDLE process, DWORD filter, const wchar_t *name)
{
    for (HMODULE module : remoteModules(process, filter))
    {
        wchar_t base[MAX_PATH];
        if (GetModuleBaseNameW(process, module, base, MAX_PATH) && !_wcsicmp(base, name))
            return module;
    }
    return nullptr;
}

bool isRemoteModuleLoaded(HANDLE process, DWORD filter, const std::filesystem::path &path)
{
    for (HMODULE module : remoteModules(process, filter))
    {
        std::wstring file(32768, L'\0');
        DWORD length = GetModuleFileNameExW(process, module, file.data(), static_cast<DWORD>(file.size()));
        if (!length)
            continue;
        file.resize(length);
        std::error_code error;
        if (std::filesystem::equivalent(file, path, error))
            return true;
    }
    return false;
}

template <typename T> bool readRemote(HANDLE process, uintptr_t address, T &value)
{
    SIZE_T read = 0;
    return ReadProcessMemory(process, reinterpret_cast<const void *>(address), &value, sizeof(T), &read) &&
           read == sizeof(T);
}

// Address of an export of a 32-bit module in the target, or 0. Export tables, names and
// forwarders all lie inside the export directory, so it is read in one call.
uintptr_t remoteExport32(HANDLE process, uintptr_t base, const char *name)
{
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS32 nt{};
    if (!readRemote(process, base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        !readRemote(process, base + dos.e_lfanew, nt) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        return 0;

    const IMAGE_DATA_DIRECTORY &entry = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (entry.Size < sizeof(IMAGE_EXPORT_DIRECTORY))
        return 0;
    std::vector<unsigned char> data(entry.Size);
    SIZE_T read = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<const void *>(base + entry.VirtualAddress), data.data(),
                           data.size(), &read) ||
        read != data.size())
        return 0;

    // Converts an RVA to a pointer into the copy, or nullptr if the range lies outside it.
    auto at = [&](DWORD rva, size_t size) -> const unsigned char * {
        if (rva < entry.VirtualAddress || rva - entry.VirtualAddress > data.size() ||
            size > data.size() - (rva - entry.VirtualAddress))
            return nullptr;
        return data.data() + (rva - entry.VirtualAddress);
    };

    IMAGE_EXPORT_DIRECTORY exports;
    std::memcpy(&exports, data.data(), sizeof(exports));
    auto names = at(exports.AddressOfNames, exports.NumberOfNames * sizeof(DWORD));
    auto ordinals = at(exports.AddressOfNameOrdinals, exports.NumberOfNames * sizeof(WORD));
    auto functions = at(exports.AddressOfFunctions, exports.NumberOfFunctions * sizeof(DWORD));
    if (!names || !ordinals || !functions)
        return 0;

    size_t length = std::strlen(name) + 1;
    for (DWORD i = 0; i < exports.NumberOfNames; ++i)
    {
        DWORD nameRva;
        std::memcpy(&nameRva, names + i * sizeof(DWORD), sizeof(nameRva));
        auto candidate = at(nameRva, length);
        if (!candidate || std::memcmp(candidate, name, length) != 0)
            continue;

        WORD ordinal;
        std::memcpy(&ordinal, ordinals + i * sizeof(WORD), sizeof(ordinal));
        if (ordinal >= exports.NumberOfFunctions)
            return 0;
        DWORD functionRva;
        std::memcpy(&functionRva, functions + ordinal * sizeof(DWORD), sizeof(functionRva));
        // An RVA inside the export directory is a forwarder string, not code.
        if (functionRva >= entry.VirtualAddress && functionRva < entry.VirtualAddress + entry.Size)
            return 0;
        return base + functionRva;
    }
    return 0;
}

} // namespace

const wchar_t *architectureName(Architecture architecture)
{
    switch (architecture)
    {
    case Architecture::X86:
        return L"32-bit";
    case Architecture::X64:
        return L"64-bit";
    default:
        return L"unsupported";
    }
}

std::wstring validateDll(const std::filesystem::path &path, Architecture &architecture)
{
    architecture = Architecture::Unknown;
    std::ifstream in(path, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!in.read(reinterpret_cast<char *>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(dos)))
        return L"Choose a readable Windows DLL.";

    // The optional header follows the file header directly; its first field is the magic.
    in.seekg(dos.e_lfanew);
    DWORD signature = 0;
    IMAGE_FILE_HEADER file{};
    WORD magic = 0;
    if (!in.read(reinterpret_cast<char *>(&signature), sizeof(signature)) ||
        signature != IMAGE_NT_SIGNATURE || !in.read(reinterpret_cast<char *>(&file), sizeof(file)) ||
        !in.read(reinterpret_cast<char *>(&magic), sizeof(magic)) || !(file.Characteristics & IMAGE_FILE_DLL))
        return L"Choose a valid Windows DLL.";

    if (file.Machine == IMAGE_FILE_MACHINE_AMD64 && magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        architecture = Architecture::X64;
    else if (file.Machine == IMAGE_FILE_MACHINE_I386 && magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
        architecture = Architecture::X86;
    else
        return L"Choose a 32-bit (x86) or 64-bit (x64) DLL. Other architectures are not supported.";
    return {};
}

std::wstring inject(DWORD pid, const std::filesystem::path &dll)
{
    auto path = std::filesystem::absolute(dll);
    Architecture dllArchitecture;
    auto error = validateDll(path, dllArchitecture);
    if (!error.empty())
        return error;

    Handle process(OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
                                   PROCESS_VM_WRITE | PROCESS_VM_READ,
                               FALSE, pid));
    if (!process)
    {
        DWORD code = GetLastError();
        error = systemError(L"Cannot open the target process", code);
        if (code == ERROR_ACCESS_DENIED)
            error += L" If the target runs as administrator, run DLL Injector as administrator.";
        return error;
    }

    Architecture target = targetArchitecture(process.get());
    if (target == Architecture::Unknown)
        return L"The target is not a 32-bit or 64-bit Intel/AMD process.";
    if (target != dllArchitecture)
        return std::wstring(L"The DLL is ") + architectureName(dllArchitecture) + L" but the target is " +
               architectureName(target) + L". Use a " + architectureName(target) + L" build of the DLL.";

    DWORD filter = target == Architecture::X86 ? LIST_MODULES_32BIT : LIST_MODULES_64BIT;
    uintptr_t loader = 0;
    if (target == Architecture::X64)
        loader =
            reinterpret_cast<uintptr_t>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
    else if (HMODULE kernel32 = findRemoteModule(process.get(), filter, L"kernel32.dll"))
        loader = remoteExport32(process.get(), reinterpret_cast<uintptr_t>(kernel32), "LoadLibraryW");
    else
        return L"The target has not finished starting (kernel32.dll is not loaded yet). Try again.";
    if (!loader)
        return L"Cannot find LoadLibraryW in the target.";

    auto value = path.wstring();
    SIZE_T size = (value.size() + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(process.get(), nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote)
        return systemError(L"Cannot allocate memory in the target");

    bool loaderFinished = true;
    if (!WriteProcessMemory(process.get(), remote, value.c_str(), size, nullptr))
        error = systemError(L"Cannot write to the target");
    else
    {
        Handle thread(CreateRemoteThread(
            process.get(), nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(loader), remote, 0, nullptr));
        if (!thread)
            error = systemError(L"Cannot start the loader thread in the target");
        else if (WaitForSingleObject(thread.get(), INFINITE) != WAIT_OBJECT_0)
        {
            error = systemError(L"Waiting for the loader failed");
            // Never release a path buffer a remote loader might still be using.
            loaderFinished = false;
        }
        else
        {
            // The exit code holds the low 32 bits of the module handle. A 64-bit module can
            // load at an address whose low 32 bits are zero, so 0 is checked against the
            // target's module list.
            DWORD result = 0;
            if (!GetExitCodeThread(thread.get(), &result))
                error = systemError(L"Cannot read the loader result");
            else if (!result && !isRemoteModuleLoaded(process.get(), filter, path))
                error =
                    L"LoadLibrary failed in the target. Check the DLL's dependencies and that it suits the "
                    L"target.";
        }
    }
    if (loaderFinished)
        VirtualFreeEx(process.get(), remote, 0, MEM_RELEASE);
    return error;
}

} // namespace app
