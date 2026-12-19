#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include <windows.h>

namespace app
{

// Entry points for the two front ends, chosen by main.cpp.
int runCli(int argc, wchar_t *argv[]);
int runGui(HINSTANCE instance, int show);

// Processes (process.cpp)

struct Process
{
    DWORD id;
    std::wstring name;
};

// Running processes sorted by name, then by ID.
std::vector<Process> processes();

// ID of the first running process with this executable name, or 0.
DWORD findProcess(const std::wstring &name);

// Injection (engine.cpp)

enum class Architecture
{
    Unknown,
    X86,
    X64
};

const wchar_t *architectureName(Architecture architecture);

// Reads the DLL's PE header. Returns an empty string and sets architecture on success,
// or an error message for the user.
std::wstring validateDll(const std::filesystem::path &path, Architecture &architecture);

// Loads the DLL into the process with LoadLibraryW on a remote thread. Works for 64-bit
// and 32-bit (WOW64) targets; the DLL must match the target. Returns an empty string on
// success, or an error message for the user.
std::wstring inject(DWORD pid, const std::filesystem::path &path);

// Profiles (config.cpp)

struct Profile
{
    std::wstring name, process, dll;
    bool wait = false;
};

struct Config
{
    std::vector<Profile> profiles;
    int selected = -1;
};

// An empty path means the default file, %APPDATA%\DllInjector\profiles.txt.
Config loadConfig(const std::filesystem::path &file = {});
void saveConfig(const Config &config, const std::filesystem::path &file = {});

} // namespace app
