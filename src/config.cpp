#include "core.h"

#include <fstream>
#include <iomanip>
#include <shlobj.h>
#include <sstream>
#include <stdexcept>

// Profiles are stored as UTF-8 text: a header line "<version> <selected index>", then one
// line per profile with quoted name, process and DLL path, and the wait flag.

namespace app
{

static std::filesystem::path configPath()
{
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &raw)))
        throw std::runtime_error("Cannot find the AppData folder.");
    std::filesystem::path path(raw);
    CoTaskMemFree(raw);
    return path / L"DllInjector" / L"profiles.txt";
}

Config loadConfig(const std::filesystem::path &filePath)
{
    Config c;
    auto path = filePath.empty() ? configPath() : filePath;
    if (!std::filesystem::exists(path))
        return c;
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("Cannot read the profiles file.");
    std::string bytes((std::istreambuf_iterator<char>(file)), {});
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                                     static_cast<int>(bytes.size()), nullptr, 0);
    if (!length)
        throw std::runtime_error("The profiles file is not valid UTF-8.");
    std::wstring value(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()),
                        value.data(), length);
    std::wistringstream in(value);
    int version = 0;
    if (!(in >> version >> c.selected) || version != 1)
        throw std::runtime_error("The profiles file is damaged.");
    Profile p;
    while (in >> std::ws && in.peek() != WEOF)
    {
        if (!(in >> std::quoted(p.name) >> std::quoted(p.process) >> std::quoted(p.dll) >> p.wait))
            throw std::runtime_error("The profiles file is damaged.");
        c.profiles.push_back(p);
    }
    if (c.selected < 0 || c.selected >= static_cast<int>(c.profiles.size()))
        c.selected = -1;
    return c;
}

void saveConfig(const Config &c, const std::filesystem::path &filePath)
{
    auto path = filePath.empty() ? configPath() : filePath;
    std::filesystem::create_directories(path.parent_path());
    auto temp = path;
    temp += L".tmp";
    std::wostringstream out;
    out << 1 << L' ' << c.selected << L'\n';
    for (const auto &p : c.profiles)
        out << std::quoted(p.name) << L' ' << std::quoted(p.process) << L' ' << std::quoted(p.dll) << L' '
            << p.wait << L'\n';
    auto value = out.str();
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                     static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (!length)
        throw std::runtime_error("A profile contains invalid text.");
    std::string bytes(length, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
                        bytes.data(), length, nullptr, nullptr);
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), bytes.size());
    file.close();
    if (!file || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot save the profiles file.");
}

} // namespace app
