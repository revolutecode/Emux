#include "Emux/Linker/CoffReader.hpp"

#include <cstring>
#include <fstream>

namespace Emux
{

namespace
{

std::uint16_t Read16(const std::uint8_t* p)
{
    return static_cast<std::uint16_t>(p[0]) |
           (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t Read32(const std::uint8_t* p)
{
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

std::string ReadStringAt(std::span<const std::uint8_t> stringTable, std::uint32_t offset)
{
    if (offset >= stringTable.size())
    {
        return {};
    }

    const char* begin = reinterpret_cast<const char*>(stringTable.data() + offset);
    const std::size_t maxLen = stringTable.size() - offset;
    const void* nul = std::memchr(begin, '\0', maxLen);
    const std::size_t len = nul
        ? static_cast<const char*>(nul) - begin
        : maxLen;
    return std::string(begin, len);
}

std::string ReadShortOrLongName(
    const std::uint8_t* field,
    std::span<const std::uint8_t> stringTable
)
{
    if (Read32(field) == 0)
    {
        return ReadStringAt(stringTable, Read32(field + 4));
    }

    const char* begin = reinterpret_cast<const char*>(field);
    const void* nul = std::memchr(begin, '\0', 8);
    const std::size_t len = nul ? static_cast<const char*>(nul) - begin : 8;
    return std::string(begin, len);
}

std::string ReadSectionName(
    const std::uint8_t* field,
    std::span<const std::uint8_t> stringTable
)
{
    const char* begin = reinterpret_cast<const char*>(field);
    const void* nul = std::memchr(begin, '\0', 8);
    const std::size_t len = nul ? static_cast<const char*>(nul) - begin : 8;
    std::string name(begin, len);
    if (!name.empty() && name[0] == '/')
    {
        try
        {
            const std::uint32_t offset = static_cast<std::uint32_t>(std::stoul(name.substr(1)));
            std::string resolved = ReadStringAt(stringTable, offset);
            if (!resolved.empty())
            {
                return resolved;
            }
        }
        catch (...)
        {
        }
    }
    return name;
}

} // namespace

bool ParseCoffObject(
    std::span<const std::uint8_t> bytes,
    CoffObject& out,
    std::string& error
)
{
    constexpr std::size_t kFileHeaderSize = 20;
    constexpr std::size_t kSectionHeaderSize = 40;
    constexpr std::size_t kSymbolSize = 18;
    constexpr std::size_t kRelocationSize = 10;

    if (bytes.size() < kFileHeaderSize)
    {
        error = "COFF object truncated (missing file header).";
        return false;
    }

    out = CoffObject{};
    out.Machine = Read16(bytes.data() + 0);
    const std::uint16_t numSections = Read16(bytes.data() + 2);
    const std::uint32_t symTablePtr = Read32(bytes.data() + 8);
    const std::uint32_t numSymbols = Read32(bytes.data() + 12);
    const std::uint16_t optHeaderSize = Read16(bytes.data() + 16);

    const std::size_t sectionTableOffset = kFileHeaderSize + optHeaderSize;
    if (sectionTableOffset + static_cast<std::size_t>(numSections) * kSectionHeaderSize > bytes.size())
    {
        error = "COFF object truncated (section headers out of bounds).";
        return false;
    }

    std::span<const std::uint8_t> stringTable;
    if (numSymbols > 0)
    {
        const std::size_t symTableBytes = static_cast<std::size_t>(numSymbols) * kSymbolSize;
        if (symTablePtr + symTableBytes > bytes.size())
        {
            error = "COFF object truncated (symbol table out of bounds).";
            return false;
        }
        const std::size_t strTableOffset = symTablePtr + symTableBytes;
        if (strTableOffset + 4 <= bytes.size())
        {
            const std::uint32_t strSize = Read32(bytes.data() + strTableOffset);
            const std::size_t available = bytes.size() - strTableOffset;
            const std::size_t clamped = strSize <= available ? strSize : available;
            stringTable = bytes.subspan(strTableOffset, clamped);
        }
    }

    out.Sections.reserve(numSections);
    for (std::uint16_t i = 0; i < numSections; ++i)
    {
        const std::uint8_t* sh = bytes.data() + sectionTableOffset + static_cast<std::size_t>(i) * kSectionHeaderSize;
        CoffObjSection section;
        section.Name = ReadSectionName(sh, stringTable);
        section.VirtualSize = Read32(sh + 8);
        const std::uint32_t rawSize = Read32(sh + 16);
        const std::uint32_t rawPtr = Read32(sh + 20);
        const std::uint32_t relocPtr = Read32(sh + 24);
        const std::uint16_t numRelocs = Read16(sh + 32);
        section.Characteristics = Read32(sh + 36);

        const bool isBss = (section.Characteristics & 0x00000080u) != 0 && rawPtr == 0;
        if (!isBss && rawSize > 0 && rawPtr > 0)
        {
            if (static_cast<std::size_t>(rawPtr) + rawSize > bytes.size())
            {
                error = "COFF section '" + section.Name + "' data out of bounds.";
                return false;
            }
            section.Data.assign(bytes.data() + rawPtr, bytes.data() + rawPtr + rawSize);
        }
        if (section.VirtualSize == 0)
        {
            section.VirtualSize = rawSize;
        }

        if (numRelocs > 0 && relocPtr > 0)
        {
            std::uint32_t actualRelocs = numRelocs;
            std::size_t relocStart = relocPtr;
            if ((section.Characteristics & 0x01000000u) != 0 && numRelocs == 0xFFFFu)
            {
                if (relocPtr + kRelocationSize > bytes.size())
                {
                    error = "COFF extended relocation count out of bounds.";
                    return false;
                }
                actualRelocs = Read32(bytes.data() + relocPtr) - 1u;
                relocStart += kRelocationSize;
            }

            if (relocStart + static_cast<std::size_t>(actualRelocs) * kRelocationSize > bytes.size())
            {
                error = "COFF relocations out of bounds in section '" + section.Name + "'.";
                return false;
            }

            section.Relocations.reserve(actualRelocs);
            for (std::uint32_t r = 0; r < actualRelocs; ++r)
            {
                const std::uint8_t* rp = bytes.data() + relocStart + static_cast<std::size_t>(r) * kRelocationSize;
                CoffObjRelocation rel;
                rel.VirtualAddress = Read32(rp + 0);
                rel.SymbolIndex = Read32(rp + 4);
                rel.Type = Read16(rp + 8);
                section.Relocations.push_back(rel);
            }
        }

        out.Sections.push_back(std::move(section));
    }

    out.Symbols.resize(numSymbols);
    for (std::uint32_t i = 0; i < numSymbols; ++i)
    {
        const std::uint8_t* sp = bytes.data() + symTablePtr + static_cast<std::size_t>(i) * kSymbolSize;
        CoffObjSymbol sym;
        sym.Name = ReadShortOrLongName(sp, stringTable);
        sym.Value = Read32(sp + 8);
        sym.SectionNumber = static_cast<std::int16_t>(Read16(sp + 12));
        sym.Type = Read16(sp + 14);
        sym.StorageClass = sp[16];
        const std::uint8_t auxCount = sp[17];
        sym.IsValid = true;

        if (sym.StorageClass == 105 && auxCount > 0 && i + 1 < numSymbols)
        {
            const std::uint8_t* aux = sp + kSymbolSize;
            sym.WeakDefaultSymbol = Read32(aux);
        }

        out.Symbols[i] = std::move(sym);
        i += auxCount;
    }

    return true;
}

bool ReadCoffObjectFile(
    const std::filesystem::path& path,
    CoffObject& out,
    std::string& error
)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
    {
        error = "could not open COFF object '" + path.string() + "'.";
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size < 0)
    {
        error = "could not determine size of '" + path.string() + "'.";
        return false;
    }

    std::vector<std::uint8_t> buffer(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (size > 0 && !file.read(reinterpret_cast<char*>(buffer.data()), size))
    {
        error = "could not read COFF object '" + path.string() + "'.";
        return false;
    }

    return ParseCoffObject(buffer, out, error);
}

} // namespace Emux
