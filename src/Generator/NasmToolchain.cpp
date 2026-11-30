#include "Emux/Generator/NasmToolchain.hpp"

#include <cstdlib>
#include <fstream>
#include <string>
#include <unordered_set>

namespace Emux
{

int NasmToolchain::Assemble(
    const std::filesystem::path& asmPath,
    const std::filesystem::path& objPath,
    Architecture arch,
    ObjectFormat objectFormat,
    const std::filesystem::path& logPath
)
{
    std::string format;
    if (arch == Architecture::X86)
    {
        format = "win32";
    }
    else
    {
        format = objectFormat == ObjectFormat::Elf ? "elf64" : "win64";
    }

    std::string command =
        "nasm -f " + format +
        " -o \"" + objPath.string() + "\"" +
        " \"" + asmPath.string() + "\"" +
        " > \"" + logPath.string() + "\" 2>&1";

    return std::system(command.c_str());
}

bool NasmToolchain::WriteEntryStub(
    const std::filesystem::path& asmPath,
    Architecture arch,
    std::string_view entry
)
{
    std::ofstream file(asmPath);
    if (!file)
    {
        return false;
    }

    if (arch == Architecture::X86)
    {
        file
            << "global _emux_entry\n"
            << "extern " << entry << "\n"
            << "extern _ExitProcess@4\n"
            << "section .text\n"
            << "_emux_entry:\n"
            << "call " << entry << "\n"
            << "push eax\n"
            << "call _ExitProcess@4\n";
    }
    else
    {
        file
            << "default rel\n"
            << "global emux_entry\n"
            << "extern " << entry << "\n"
            << "extern ExitProcess\n"
            << "section .text\n"
            << "emux_entry:\n"
            << "and rsp, -16\n"
            << "sub rsp, 32\n"
            << "call " << entry << "\n"
            << "mov ecx, eax\n"
            << "call ExitProcess\n";
    }

    return static_cast<bool>(file);
}

} // namespace Emux
