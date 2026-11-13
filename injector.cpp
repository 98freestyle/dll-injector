// General-purpose DLL injector (LoadLibrary method).
// Usage: injector.exe <process.exe> <path\to\file.dll>
// Example: injector.exe BlackOps3.exe Scropts.QOL.v3.2.5.dll
//
// Build as x64 to inject into 64-bit games (BO3 is 64-bit).

#include <windows.h>
#include <tlhelp32.h>
#include <filesystem>
#include <iostream>
#include <string>

static DWORD FindProcess(const std::wstring& name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD pid = 0;

    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, name.c_str()) == 0) {
                pid = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return pid;
}

static int Fail(const wchar_t* what) {
    std::wcerr << L"[!] " << what << L" (error " << GetLastError() << L")\n";
    return 1;
}

int wmain(int argc, wchar_t* argv[]) {
    if (argc < 3) {
        std::wcout << L"Usage: injector.exe <process.exe> <path\\to\\file.dll>\n";
        return 1;
    }

    std::wstring procName = argv[1];
    std::filesystem::path dllPath = std::filesystem::absolute(argv[2]);

    if (!std::filesystem::exists(dllPath)) {
        std::wcerr << L"[!] DLL not found: " << dllPath.wstring() << L"\n";
        return 1;
    }

    // Find the target, waiting for it if it isn't running yet.
    DWORD pid = FindProcess(procName);
    if (!pid) {
        std::wcout << L"[*] Waiting for " << procName << L" to start...\n";
        while (!(pid = FindProcess(procName))) Sleep(500);
        std::wcout << L"[*] Found it, giving it 10s to finish loading...\n";
        Sleep(10000);
    }
    std::wcout << L"[*] " << procName << L" PID: " << pid << L"\n";

    HANDLE proc = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                              PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                              FALSE, pid);
    if (!proc) return Fail(L"OpenProcess failed - try running as administrator");

    // Write the DLL path into the target's memory.
    std::wstring path = dllPath.wstring();
    SIZE_T size = (path.size() + 1) * sizeof(wchar_t);

    LPVOID remote = VirtualAllocEx(proc, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { CloseHandle(proc); return Fail(L"VirtualAllocEx failed"); }

    if (!WriteProcessMemory(proc, remote, path.c_str(), size, nullptr)) {
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return Fail(L"WriteProcessMemory failed");
    }

    // Have the target call LoadLibraryW(path) on a new thread.
    auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));

    HANDLE thread = CreateRemoteThread(proc, nullptr, 0, loadLibrary, remote, 0, nullptr);
    if (!thread) {
        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);
        return Fail(L"CreateRemoteThread failed");
    }

    WaitForSingleObject(thread, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeThread(thread, &exitCode);  // nonzero = LoadLibrary returned a module

    CloseHandle(thread);
    VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
    CloseHandle(proc);

    if (exitCode == 0) {
        std::wcerr << L"[!] LoadLibrary failed inside the target (wrong bitness, or the DLL crashed on load)\n";
        return 1;
    }

    std::wcout << L"[+] Injected " << dllPath.filename().wstring() << L"\n";
    return 0;
}
