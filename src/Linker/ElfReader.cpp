#include "Emux/Linker/ElfReader.hpp"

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

std::uint64_t Read64(const std::uint8_t* p)
{
    return static_cast<std::uint64_t>(Read32(p)) |
           (static_cast<std::uint64_t>(Read32(p + 4)) << 32);
}

std::string ReadCString(std::span<const std::uint8_t> table, std::uint32_t offset)
{
    if (offset >= table.size()) return {};
    const char* begin = reinterpret_cast<const char*>(table.data() + offset);
    const std::size_t maxLen = table.size() - offset;
    const void* nul = std::memchr(begin, '\0', maxLen);
    const std::size_t len = nul ? static_cast<const char*>(nul) - begin : maxLen;
    return std::string(begin, len);
}

} // namespace

// Tamanhos de estruturas ELF por classe.
constexpr std::size_t kElf32EhdrSize = 52;
constexpr std::size_t kElf32ShdrSize = 40;
constexpr std::size_t kElf32SymSize = 16;
constexpr std::size_t kElf32RelSize = 8;

constexpr std::size_t kElf64EhdrSize = 64;
constexpr std::size_t kElf64ShdrSize = 64;
constexpr std::size_t kElf64SymSize = 24;
constexpr std::size_t kElf64RelaSize = 24;

bool ParseElfObject(
    std::span<const std::uint8_t> bytes,
    ElfObject& out,
    std::string& error
)
{
    bool is32 = false;
    std::uint16_t type = 0, machine = 0, shentsize = 0, shnum = 0, shstrndx = 0;
    std::uint64_t shoff = 0;

    if (bytes.size() < 16)
    {
        error = "ELF object truncated (missing identification).";
        return false;
    }

    if (bytes[0] != 0x7F || bytes[1] != 'E' || bytes[2] != 'L' || bytes[3] != 'F')
    {
        error = "not an ELF file.";
        return false;
    }
    if (bytes[5] != 1) // ELFDATA2LSB
    {
        error = "only little-endian ELF objects are supported.";
        return false;
    }

    const std::uint8_t eiClass = bytes[4]; // 1 = ELFCLASS32, 2 = ELFCLASS64
    if (eiClass != 1 && eiClass != 2)
    {
        error = "unsupported ELF class (only ELF32 and ELF64 are supported).";
        return false;
    }
    is32 = (eiClass == 1);

    type = Read16(bytes.data() + 16);
    machine = Read16(bytes.data() + 18);

    if (is32)
    {
        if (bytes.size() < 52)
        {
            error = "ELF32 object truncated (missing header).";
            return false;
        }
        shoff = Read32(bytes.data() + 32);
        shentsize = Read16(bytes.data() + 46);
        shnum = Read16(bytes.data() + 48);
        shstrndx = Read16(bytes.data() + 50);
    }
    else
    {
        if (bytes.size() < 64)
        {
            error = "ELF64 object truncated (missing header).";
            return false;
        }
        shoff = Read64(bytes.data() + 40);
        shentsize = Read16(bytes.data() + 58);
        shnum = Read16(bytes.data() + 60);
        shstrndx = Read16(bytes.data() + 62);
    }

    out = ElfObject{};
    out.Type = type;
    out.Machine = machine;

    const std::size_t shdrSize = is32 ? 40ull : 64ull;
    if (shentsize < shdrSize || shoff + static_cast<std::uint64_t>(shnum) * shentsize > bytes.size())
    {
        error = "ELF section headers out of bounds.";
        return false;
    }

    struct RawShdr
    {
        std::uint32_t NameOff = 0;
        std::uint32_t Type = 0;
        std::uint64_t Flags = 0;
        std::uint64_t Offset = 0;
        std::uint64_t Size = 0;
        std::uint32_t Link = 0;
        std::uint32_t Info = 0;
        std::uint64_t Align = 1;
        std::uint64_t EntSize = 0;
    };

    std::vector<RawShdr> rawShdrs(shnum);
    for (std::uint16_t i = 0; i < shnum; ++i)
    {
        const std::uint8_t* sp = bytes.data() + shoff + static_cast<std::size_t>(i) * shentsize;
        rawShdrs[i].NameOff = Read32(sp + 0);
        rawShdrs[i].Type = Read32(sp + 4);
        if (is32)
        {
            rawShdrs[i].Flags = Read32(sp + 8);
            rawShdrs[i].Offset = Read32(sp + 16);
            rawShdrs[i].Size = Read32(sp + 20);
            rawShdrs[i].Link = Read32(sp + 24);
            rawShdrs[i].Info = Read32(sp + 28);
            rawShdrs[i].Align = Read32(sp + 32);
            rawShdrs[i].EntSize = Read32(sp + 36);
        }
        else
        {
            rawShdrs[i].Flags = Read64(sp + 8);
            rawShdrs[i].Offset = Read64(sp + 24);
            rawShdrs[i].Size = Read64(sp + 32);
            rawShdrs[i].Link = Read32(sp + 40);
            rawShdrs[i].Info = Read32(sp + 44);
            rawShdrs[i].Align = Read64(sp + 48);
            rawShdrs[i].EntSize = Read64(sp + 56);
        }
    }

    std::span<const std::uint8_t> shstrtab;
    if (shstrndx < shnum && rawShdrs[shstrndx].Offset + rawShdrs[shstrndx].Size <= bytes.size())
    {
        shstrtab = bytes.subspan(rawShdrs[shstrndx].Offset, rawShdrs[shstrndx].Size);
    }

    out.Sections.resize(shnum);
    std::uint32_t symtabIdx = 0;
    bool hasSymtab = false;

    for (std::uint16_t i = 0; i < shnum; ++i)
    {
        const RawShdr& r = rawShdrs[i];
        ElfObjSection& sec = out.Sections[i];
        sec.Name = ReadCString(shstrtab, r.NameOff);
        sec.Type = r.Type;
        sec.Flags = r.Flags;
        sec.Size = r.Size;
        sec.Align = r.Align > 0 ? r.Align : 1;

        if (r.Type != 8 && r.Size > 0) // not SHT_NOBITS
        {
            if (r.Offset + r.Size > bytes.size())
            {
                error = "ELF section '" + sec.Name + "' data out of bounds.";
                return false;
            }
            sec.Data.assign(bytes.data() + r.Offset, bytes.data() + r.Offset + r.Size);
        }

        if (r.Type == 2) // SHT_SYMTAB
        {
            symtabIdx = i;
            hasSymtab = true;
        }
    }

    if (hasSymtab)
    {
        const RawShdr& symSh = rawShdrs[symtabIdx];
        std::span<const std::uint8_t> strtab;
        if (symSh.Link < shnum && rawShdrs[symSh.Link].Offset + rawShdrs[symSh.Link].Size <= bytes.size())
        {
            strtab = bytes.subspan(rawShdrs[symSh.Link].Offset, rawShdrs[symSh.Link].Size);
        }

        const std::size_t symSize = is32 ? kElf32SymSize : kElf64SymSize;
        const std::size_t entSize = symSh.EntSize >= symSize ? symSh.EntSize : symSize;
        const std::size_t count = symSh.Size / entSize;
        out.Symbols.resize(count);

        for (std::size_t i = 0; i < count; ++i)
        {
            const std::uint8_t* sp = bytes.data() + symSh.Offset + i * entSize;
            ElfObjSymbol& sym = out.Symbols[i];
            sym.Name = ReadCString(strtab, Read32(sp + 0));
            std::uint8_t info = 0;
            if (is32)
            {
                sym.Value = Read32(sp + 4);
                sym.Size = Read32(sp + 8);
                info = sp[12];
                sym.SectionIndex = Read16(sp + 14);
            }
            else
            {
                info = sp[4];
                sym.SectionIndex = Read16(sp + 6);
                sym.Value = Read64(sp + 8);
                sym.Size = Read64(sp + 16);
            }
            sym.Bind = static_cast<std::uint8_t>(info >> 4);
            sym.Type = static_cast<std::uint8_t>(info & 0x0Fu);
        }
    }

    for (std::uint16_t i = 0; i < shnum; ++i)
    {
        const RawShdr& r = rawShdrs[i];
        const bool isRela = (r.Type == 4);
        if (!isRela && r.Type != 9) continue; // SHT_RELA (4) ou SHT_REL (9)
        if (r.Info >= shnum) continue;

        std::size_t entSize = 0;
        if (is32) entSize = isRela ? 12u : kElf32RelSize;
        else entSize = isRela ? kElf64RelaSize : 16u;
        if (entSize == 0) continue;
        const std::size_t count = r.Size / entSize;
        ElfObjSection& target = out.Sections[r.Info];
        target.Relocations.reserve(target.Relocations.size() + count);

        for (std::size_t k = 0; k < count; ++k)
        {
            const std::uint8_t* rp = bytes.data() + r.Offset + k * entSize;
            ElfObjRelocation rel;
            if (is32)
            {
                rel.Offset = Read32(rp + 0);
                const std::uint32_t info = Read32(rp + 4);
                rel.SymbolIndex = static_cast<std::uint32_t>(info >> 8);
                rel.Type = static_cast<std::uint32_t>(info & 0xFFu);
                rel.Addend = isRela ? static_cast<std::int64_t>(Read32(rp + 8)) : 0;
            }
            else
            {
                rel.Offset = Read64(rp + 0);
                const std::uint64_t info = Read64(rp + 8);
                rel.SymbolIndex = static_cast<std::uint32_t>(info >> 32);
                rel.Type = static_cast<std::uint32_t>(info & 0xFFFFFFFFull);
                rel.Addend = isRela ? static_cast<std::int64_t>(Read64(rp + 16)) : 0;
            }
            target.Relocations.push_back(rel);
        }
    }

    return true;
}

bool ReadElfObjectFile(
    const std::filesystem::path& path,
    ElfObject& out,
    std::string& error
)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
    {
        error = "could not open ELF object '" + path.string() + "'.";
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
        error = "could not read ELF object '" + path.string() + "'.";
        return false;
    }

    return ParseElfObject(buffer, out, error);
}

} // namespace Emux
