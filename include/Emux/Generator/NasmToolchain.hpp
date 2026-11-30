#pragma once

#include <Emux/Core/Arch.hpp>
#include <Emux/Core/Subsystem.hpp>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Emux
{

// Formato do objeto relocavel produzido pelo NASM. O linker gcc consome COFF
// (win64/win32); o libtcc so le ELF, mesmo quando o alvo final e PE.
enum class ObjectFormat
{
    Coff,
    Elf
};

// Invólucro das ferramentas de montagem (nasm) usado pelos backends que
// emitem assembly. O link vive na etapa Linker.
class NasmToolchain
{
public:
    static int Assemble(
        const std::filesystem::path& asmPath,
        const std::filesystem::path& objPath,
        Architecture arch,
        ObjectFormat format,
        const std::filesystem::path& logPath
    );

    static bool WriteEntryStub(
        const std::filesystem::path& asmPath,
        Architecture arch,
        std::string_view entry
    );
};

} // namespace Emux
