#include "Emux/Linker/Linker.hpp"

#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_set>

namespace Emux
{

int GccLinker::Link(const LinkRequest& request)
{
    if (request.CreateArchive)
    {
        std::string command = "ar rcs \"" + request.Output.string() + "\"";
        for (const std::filesystem::path& object : request.Objects)
        {
            command += " \"" + object.string() + "\"";
        }
        command += " > \"" + request.LogPath.string() + "\" 2>&1";
        return std::system(command.c_str());
    }

    std::string command = "gcc ";
    if (request.Arch == Architecture::X86)
    {
        command += "-m32 ";
    }

    for (const std::filesystem::path& object : request.Objects)
    {
        command += "\"" + object.string() + "\" ";
    }

    command +=
        "-o \"" + request.Output.string() + "\" " +
        "-nostdlib -e " + request.Entry + " -Wl,--entry=" + request.Entry +
        " -Wl,--subsystem," + SubsystemName(request.Subsystem) +
        " -lkernel32";

    std::unordered_set<std::string> linked = { "kernel32" };
    for (const std::string& library : request.Libraries)
    {
        std::string name = library;
        for (std::string_view suffix : { ".dll", ".lib", ".a" })
        {
            if (name.size() > suffix.size() && name.ends_with(suffix))
            {
                name.resize(name.size() - suffix.size());
            }
        }

        if (name.empty() || !linked.insert(name).second)
        {
            continue;
        }

        command += " -l" + name;
    }

    command += " > \"" + request.LogPath.string() + "\" 2>&1";

    return std::system(command.c_str());
}

} // namespace Emux
