#include "core.h"
#include <fstream>
#include <iostream>
int main()
{
    const auto path = std::filesystem::current_path() / L"config-test" / L"profiles.txt";
    try
    {
        app::Config original;
        original.selected = 0;
        original.profiles.push_back(
            {L"Test \"profile\" \u03A9", L"sample.exe", L"C:\\DLLs\\\u65E5\u672C.dll", true});
        app::saveConfig(original, path);
        auto loaded = app::loadConfig(path);
        if (loaded.selected != 0 || loaded.profiles.size() != 1 ||
            loaded.profiles[0].name != original.profiles[0].name ||
            loaded.profiles[0].dll != original.profiles[0].dll || !loaded.profiles[0].wait)
            return 1;
        original.profiles.clear();
        original.selected = -1;
        app::saveConfig(original, path);
        loaded = app::loadConfig(path);
        if (loaded.selected != -1 || !loaded.profiles.empty())
            return 2;
        {
            std::ofstream corrupt(path);
            corrupt << "invalid";
        }
        bool rejected = false;
        try
        {
            app::loadConfig(path);
        }
        catch (const std::exception &)
        {
            rejected = true;
        }
        std::filesystem::remove(path);
        return rejected ? 0 : 3;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what();
        return 4;
    }
}
