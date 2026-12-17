#pragma once
#include <filesystem>
#include <string>
#include <vector>
#include <windows.h>
namespace app
{
const wchar_t *architecture();
int runCli(int argc, wchar_t *argv[]);
int runGui(HINSTANCE instance, int show);
struct Process
{
    DWORD id;
    std::wstring name;
};
std::vector<Process> processes();
DWORD findProcess(const std::wstring &name);
std::wstring inject(DWORD pid, const std::filesystem::path &path);
std::wstring validateDll(const std::filesystem::path &path);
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
Config loadConfig(const std::filesystem::path &file = {});
void saveConfig(const Config &config, const std::filesystem::path &file = {});
} // namespace app
