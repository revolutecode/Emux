#include "Emux/Linker/Linker.hpp"
#include "Emux/Linker/CoffReader.hpp"
#include "Emux/Linker/ElfReader.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Emux
{

namespace
{

constexpr std::uint64_t kImageBase64 = 0x140000000ull;
constexpr std::uint32_t kImageBase32 = 0x00400000u;
constexpr std::uint32_t kSectionAlignment = 0x1000u;
constexpr std::uint32_t kFileAlignment = 0x200u;
constexpr std::uint32_t kHeaderSize = 0x400u;

constexpr std::uint16_t kCoffMachineI386 = 0x014Cu;
constexpr std::uint16_t kCoffMachineAmd64 = 0x8664u;
constexpr std::uint32_t kScnCntCode = 0x00000020u;
constexpr std::uint32_t kScnCntInitData = 0x00000040u;
constexpr std::uint32_t kScnCntUninitData = 0x00000080u;
constexpr std::uint32_t kScnLnkInfo = 0x00000200u;
constexpr std::uint32_t kScnLnkRemove = 0x00000800u;
constexpr std::uint32_t kScnLnkComdat = 0x00001000u;
constexpr std::uint32_t kScnMemExecute = 0x20000000u;
constexpr std::uint32_t kScnMemRead = 0x40000000u;
constexpr std::uint32_t kScnMemWrite = 0x80000000u;

std::uint32_t AlignUp(std::uint32_t value, std::uint32_t align)
{
    return (value + align - 1u) & ~(align - 1u);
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

void Write16(std::vector<std::uint8_t>& buf, std::size_t off, std::uint16_t v)
{
    buf[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
}

void Write32(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v)
{
    buf[off + 0] = static_cast<std::uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    buf[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    buf[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

void Write64(std::vector<std::uint8_t>& buf, std::size_t off, std::uint64_t v)
{
    Write32(buf, off + 0, static_cast<std::uint32_t>(v & 0xFFFFFFFFull));
    Write32(buf, off + 4, static_cast<std::uint32_t>((v >> 32) & 0xFFFFFFFFull));
}

void WriteLog(const std::filesystem::path& path, const std::string& text)
{
    std::ofstream log(path, std::ios::trunc | std::ios::binary);
    if (log)
    {
        log.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
}

std::string StripLibSuffix(std::string name)
{
    for (std::string_view suffix : { ".dll", ".lib", ".a", ".def" })
    {
        if (name.size() > suffix.size())
        {
            std::string tail = name.substr(name.size() - suffix.size());
            std::transform(tail.begin(), tail.end(), tail.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (tail == suffix)
            {
                name.resize(name.size() - suffix.size());
                break;
            }
        }
    }
    return name;
}

std::string Trim(std::string_view s)
{
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

std::string MachineName(std::uint16_t machine)
{
    switch (machine)
    {
        case kCoffMachineI386: return "I386 (0x014C)";
        case kCoffMachineAmd64: return "AMD64 (0x8664)";
        default:
        {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "0x%04X", static_cast<unsigned>(machine));
            return buf;
        }
    }
}

// Nomes de simbolos COFF x86 trazem decoracao (cdecl `_name`, stdcall
// `_name@N`, fastcall `@name@N`), enquanto os .def listam o nome exportado
// sem decoracao. Devolve candidatos do mais literal para o mais despido.
std::vector<std::string> ImportNameCandidatesX86(std::string_view raw)
{
    std::vector<std::string> out;
    auto add = [&](std::string candidate)
    {
        if (candidate.empty()) return;
        if (std::find(out.begin(), out.end(), candidate) == out.end())
        {
            out.push_back(std::move(candidate));
        }
    };
    auto stripLeading = [](std::string value)
    {
        if (!value.empty() && (value.front() == '_' || value.front() == '@'))
        {
            value.erase(0, 1);
        }
        return value;
    };
    auto stripTrailingArity = [](std::string value)
    {
        const std::size_t at = value.rfind('@');
        if (at != std::string::npos && at + 1 < value.size() &&
            std::all_of(value.begin() + static_cast<std::ptrdiff_t>(at + 1), value.end(),
                        [](unsigned char c) { return std::isdigit(c) != 0; }))
        {
            value.resize(at);
        }
        return value;
    };

    const std::string original(raw);
    add(original);
    const std::string withoutLeading = stripLeading(original);
    add(withoutLeading);
    const std::string withoutArity = stripTrailingArity(original);
    add(withoutArity);
    add(stripLeading(withoutArity));
    add(stripTrailingArity(withoutLeading));
    return out;
}

void LoadDefFile(
    const std::filesystem::path& path,
    std::string defaultDll,
    std::unordered_map<std::string, std::string>& exportToDll
)
{
    std::ifstream in(path);
    if (!in) return;

    std::string dllName = std::move(defaultDll);
    bool inExports = false;
    std::string line;
    while (std::getline(in, line))
    {
        const std::size_t semi = line.find(';');
        if (semi != std::string::npos) line.resize(semi);
        std::string t = Trim(line);
        if (t.empty()) continue;

        if (t.rfind("LIBRARY", 0) == 0 && (t.size() == 7 || std::isspace(static_cast<unsigned char>(t[7]))))
        {
            std::string arg = Trim(std::string_view(t).substr(7));
            if (!arg.empty())
            {
                if (arg.front() == '"' && arg.back() == '"' && arg.size() >= 2)
                {
                    arg = arg.substr(1, arg.size() - 2);
                }
                dllName = arg;
                if (dllName.find('.') == std::string::npos) dllName += ".dll";
            }
            continue;
        }

        if (t == "EXPORTS")
        {
            inExports = true;
            continue;
        }

        if (!inExports) continue;

        std::istringstream iss(t);
        std::string sym;
        iss >> sym;
        if (sym.empty()) continue;

        const std::size_t eq = sym.find('=');
        if (eq != std::string::npos) sym.resize(eq);
        const std::size_t at = sym.find('@');
        if (at != std::string::npos) sym.resize(at);

        if (!sym.empty())
        {
            exportToDll.emplace(sym, dllName);
        }
    }
}

enum class Bucket
{
    Ignore,
    Text,
    RData,
    Data,
    Bss
};

Bucket ClassifySection(const CoffObjSection& sec)
{
    if ((sec.Characteristics & (kScnLnkInfo | kScnLnkRemove)) != 0)
    {
        return Bucket::Ignore;
    }

    if (sec.Name.starts_with(".debug") ||
        sec.Name.starts_with(".eh_frame") ||
        sec.Name.starts_with(".note") ||
        sec.Name == ".drectve")
    {
        return Bucket::Ignore;
    }

    if (sec.Name.starts_with(".text") || (sec.Characteristics & kScnCntCode) != 0)
    {
        return Bucket::Text;
    }

    if (sec.Name.starts_with(".bss") ||
        ((sec.Characteristics & kScnCntUninitData) != 0 && sec.Data.empty()))
    {
        return Bucket::Bss;
    }

    if (sec.Name.starts_with(".rdata") || sec.Name.starts_with(".rodata"))
    {
        return Bucket::RData;
    }

    if (sec.Name.starts_with(".data"))
    {
        return Bucket::Data;
    }

    if ((sec.Characteristics & kScnMemWrite) != 0)
    {
        return Bucket::Data;
    }

    if ((sec.Characteristics & kScnCntInitData) != 0)
    {
        return Bucket::RData;
    }

    return Bucket::Ignore;
}

struct PlacedSection
{
    Bucket Kind = Bucket::Ignore;
    std::uint32_t OffsetInBucket = 0;
};

struct ResolvedTarget
{
    enum class Type { Section, ImportThunk, ImportSlot, Absolute };
    Type Kind = Type::Section;
    Bucket Sec = Bucket::Text;
    std::uint32_t Offset = 0;
    std::size_t ImportIndex = 0;
};

int LinkElf64(const LinkRequest& request)
{
    constexpr std::uint64_t kElfBase = 0x400000ull;
    constexpr std::uint64_t kPageSize = 0x1000ull;
    constexpr std::uint16_t kEtRel = 1u;
    constexpr std::uint16_t kEtExec = 2u;
    constexpr std::uint16_t kEmX86_64 = 62u;
    constexpr std::uint32_t kShtProgbits = 1u;
    constexpr std::uint32_t kShtStrtab = 3u;
    constexpr std::uint32_t kShtNobits = 8u;
    constexpr std::uint64_t kShfWrite = 0x1ull;
    constexpr std::uint64_t kShfAlloc = 0x2ull;
    constexpr std::uint64_t kShfExecInstr = 0x4ull;
    constexpr std::uint16_t kShnAbs = 0xFFF1u;
    constexpr std::uint16_t kShnCommon = 0xFFF2u;

    auto alignUp64 = [](std::uint64_t v, std::uint64_t a) -> std::uint64_t
    {
        return (v + a - 1ull) & ~(a - 1ull);
    };

    std::vector<ElfObject> objects;
    std::vector<std::string> objectNames;
    objects.reserve(request.Objects.size());

    for (const std::filesystem::path& path : request.Objects)
    {
        ElfObject obj;
        std::string err;
        if (!ReadElfObjectFile(path, obj, err))
        {
            WriteLog(request.LogPath, err + "\n");
            return 1;
        }
        if (obj.Type != kEtRel || obj.Machine != kEmX86_64)
        {
            WriteLog(request.LogPath, "ELF object '" + path.string() + "' is not relocatable x86_64.\n");
            return 1;
        }
        objects.push_back(std::move(obj));
        objectNames.push_back(path.filename().string());
    }

    std::vector<std::uint8_t> textBytes;
    std::vector<std::uint8_t> rodataBytes;
    std::vector<std::uint8_t> dataBytes;
    std::uint64_t bssSize = 0;

    auto appendTo = [&](std::vector<std::uint8_t>& buf, const std::vector<std::uint8_t>& src, std::uint64_t size, std::uint64_t align) -> std::uint32_t
    {
        const std::uint64_t a = std::max<std::uint64_t>(align, 16ull);
        const std::uint64_t off = alignUp64(buf.size(), a);
        buf.resize(static_cast<std::size_t>(off), 0);
        buf.insert(buf.end(), src.begin(), src.end());
        if (size > src.size()) buf.resize(static_cast<std::size_t>(off + size), 0);
        return static_cast<std::uint32_t>(off);
    };

    std::vector<std::vector<PlacedSection>> placements(objects.size());
    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const ElfObject& obj = objects[oi];
        placements[oi].resize(obj.Sections.size());
        for (std::size_t si = 0; si < obj.Sections.size(); ++si)
        {
            const ElfObjSection& sec = obj.Sections[si];
            if ((sec.Flags & kShfAlloc) == 0) continue;

            // Metadados de unwind do TinyCC (ex.: objeto C gerado pelo
            // libtcc) nao participam no executavel ELF final.
            if (sec.Name == ".pdata" || sec.Name.starts_with(".pdata.") ||
                sec.Name == ".xdata" || sec.Name.starts_with(".xdata.") ||
                sec.Name.starts_with(".eh_frame"))
            {
                placements[oi][si] = PlacedSection{ Bucket::Ignore, 0 };
                continue;
            }

            if (sec.Type == kShtNobits)
            {
                const std::uint64_t a = std::max<std::uint64_t>(sec.Align, 16ull);
                const std::uint64_t off = alignUp64(bssSize, a);
                placements[oi][si] = PlacedSection{ Bucket::Bss, static_cast<std::uint32_t>(off) };
                bssSize = off + sec.Size;
            }
            else if ((sec.Flags & kShfExecInstr) != 0)
            {
                placements[oi][si] = PlacedSection{ Bucket::Text, appendTo(textBytes, sec.Data, sec.Size, sec.Align) };
            }
            else if ((sec.Flags & kShfWrite) != 0)
            {
                placements[oi][si] = PlacedSection{ Bucket::Data, appendTo(dataBytes, sec.Data, sec.Size, sec.Align) };
            }
            else
            {
                placements[oi][si] = PlacedSection{ Bucket::RData, appendTo(rodataBytes, sec.Data, sec.Size, sec.Align) };
            }
        }
    }

    struct ElfResolved
    {
        bool IsAbsolute = false;
        Bucket Sec = Bucket::Text;
        std::uint64_t Offset = 0;
        bool IsWeak = false;
    };
    std::unordered_map<std::string, ElfResolved> globals;

    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const ElfObject& obj = objects[oi];
        for (const ElfObjSymbol& sym : obj.Symbols)
        {
            if (sym.Bind == 0 || sym.Name.empty()) continue; // skip LOCAL / unnamed

            if (sym.SectionIndex == kShnCommon)
            {
                if (!globals.contains(sym.Name))
                {
                    const std::uint64_t off = alignUp64(bssSize, 16ull);
                    bssSize = off + sym.Size;
                    globals.emplace(sym.Name, ElfResolved{ false, Bucket::Bss, off, sym.Bind == 2 });
                }
                continue;
            }

            if (sym.SectionIndex == 0) continue; // SHN_UNDEF

            ElfResolved res;
            res.IsWeak = (sym.Bind == 2);
            if (sym.SectionIndex == kShnAbs)
            {
                res.IsAbsolute = true;
                res.Offset = sym.Value;
            }
            else if (sym.SectionIndex < obj.Sections.size())
            {
                const PlacedSection& placed = placements[oi][sym.SectionIndex];
                if (placed.Kind == Bucket::Ignore) continue;
                res.Sec = placed.Kind;
                res.Offset = placed.OffsetInBucket + sym.Value;
            }
            else
            {
                continue;
            }

            auto it = globals.find(sym.Name);
            if (it == globals.end())
            {
                globals.emplace(sym.Name, res);
            }
            else if (it->second.IsWeak && !res.IsWeak)
            {
                it->second = res;
            }
            else if (!it->second.IsWeak && !res.IsWeak)
            {
                WriteLog(request.LogPath, "duplicate ELF symbol '" + sym.Name + "' in " + objectNames[oi] + ".\n");
                return 1;
            }
        }
    }

    const auto entryIt = globals.find(request.Entry);
    if (entryIt == globals.end() || entryIt->second.IsAbsolute || entryIt->second.Sec != Bucket::Text)
    {
        WriteLog(request.LogPath, "ELF entry symbol '" + request.Entry + "' not found in .text.\n");
        return 1;
    }

    // Layout:
    //   File [0 .. text/rodata end) -> PT_LOAD RX at kElfBase
    //   File [dataFileOff .. dataEnd) -> PT_LOAD RW at dataVaddr (page-aligned)
    const std::uint64_t textFileOff = kPageSize;
    const std::uint64_t textVaddr = kElfBase + textFileOff;
    const std::uint64_t rodataFileOff = alignUp64(textFileOff + textBytes.size(), 16ull);
    const std::uint64_t rodataVaddr = kElfBase + rodataFileOff;
    const std::uint64_t rxEndFileOff = rodataFileOff + rodataBytes.size();

    const bool hasRw = !dataBytes.empty() || bssSize > 0;
    const std::uint64_t dataFileOff = alignUp64(rxEndFileOff, kPageSize);
    const std::uint64_t dataVaddr = kElfBase + dataFileOff + kPageSize; // distinct virtual page from RX
    // Keep vaddr % kPageSize == fileOff % kPageSize (both 0!).
    const std::uint64_t bssVaddr = dataVaddr + alignUp64(dataBytes.size(), 16ull);
    const std::uint64_t rwFileEnd = dataFileOff + dataBytes.size();

    auto bucketVaddr = [&](Bucket b) -> std::uint64_t
    {
        switch (b)
        {
            case Bucket::Text: return textVaddr;
            case Bucket::RData: return rodataVaddr;
            case Bucket::Data: return dataVaddr;
            case Bucket::Bss: return bssVaddr;
            default: return 0;
        }
    };

    auto bucketBuf = [&](Bucket b) -> std::vector<std::uint8_t>*
    {
        switch (b)
        {
            case Bucket::Text: return &textBytes;
            case Bucket::RData: return &rodataBytes;
            case Bucket::Data: return &dataBytes;
            default: return nullptr;
        }
    };

    // Apply RELA relocations.
    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const ElfObject& obj = objects[oi];
        for (std::size_t si = 0; si < obj.Sections.size(); ++si)
        {
            const PlacedSection& placed = placements[oi][si];
            if (placed.Kind == Bucket::Ignore || placed.Kind == Bucket::Bss) continue;

            std::vector<std::uint8_t>* buf = bucketBuf(placed.Kind);
            if (!buf) continue;

            for (const ElfObjRelocation& rel : obj.Sections[si].Relocations)
            {
                if (rel.SymbolIndex >= obj.Symbols.size())
                {
                    WriteLog(request.LogPath, "invalid ELF relocation symbol index in " + objectNames[oi] + ".\n");
                    return 1;
                }

                const ElfObjSymbol& sym = obj.Symbols[rel.SymbolIndex];
                std::uint64_t targetVaddr = 0;

                if (sym.Bind == 0) // STB_LOCAL
                {
                    if (sym.SectionIndex == kShnAbs)
                    {
                        targetVaddr = sym.Value;
                    }
                    else if (sym.SectionIndex < obj.Sections.size() &&
                             placements[oi][sym.SectionIndex].Kind != Bucket::Ignore)
                    {
                        const PlacedSection& targetPlaced = placements[oi][sym.SectionIndex];
                        targetVaddr = bucketVaddr(targetPlaced.Kind) + targetPlaced.OffsetInBucket + sym.Value;
                    }
                    else
                    {
                        WriteLog(request.LogPath, "invalid local ELF symbol '" + sym.Name + "' in " + objectNames[oi] + ".\n");
                        return 1;
                    }
                }
                else
                {
                    const auto git = globals.find(sym.Name);
                    if (git == globals.end())
                    {
                        WriteLog(request.LogPath, "undefined ELF symbol '" + sym.Name + "' referenced by " + objectNames[oi] + ".\n");
                        return 1;
                    }
                    targetVaddr = git->second.IsAbsolute
                        ? git->second.Offset
                        : bucketVaddr(git->second.Sec) + git->second.Offset;
                }

                const std::uint64_t locOff = placed.OffsetInBucket + rel.Offset;
                const std::uint64_t locVaddr = bucketVaddr(placed.Kind) + locOff;
                const std::int64_t val = static_cast<std::int64_t>(targetVaddr) + rel.Addend;

                switch (rel.Type)
                {
                    case 1: // R_X86_64_64
                        if (locOff + 8 <= buf->size()) Write64(*buf, static_cast<std::size_t>(locOff), static_cast<std::uint64_t>(val));
                        break;
                    case 2: // R_X86_64_PC32
                    case 4: // R_X86_64_PLT32
                        if (locOff + 4 <= buf->size())
                        {
                            const std::int64_t pcRel = val - static_cast<std::int64_t>(locVaddr);
                            Write32(*buf, static_cast<std::size_t>(locOff), static_cast<std::uint32_t>(static_cast<std::int32_t>(pcRel)));
                        }
                        break;
                    case 10: // R_X86_64_32
                    case 11: // R_X86_64_32S
                        if (locOff + 4 <= buf->size()) Write32(*buf, static_cast<std::size_t>(locOff), static_cast<std::uint32_t>(val));
                        break;
                    case 8: // R_X86_64_RELATIVE
                        // R_X86_64_RELATIVE nao e tratada no linking builtin
                        // para PE32+; ignorada.
                        break;
                    default:
                        WriteLog(request.LogPath, "unsupported ELF relocation type " + std::to_string(rel.Type) + ".\n");
                        return 1;
                }
            }
        }
    }

    // Build .shstrtab and section headers for clean inspection with readelf/objdump.
    std::vector<std::uint8_t> shstrtab = { 0 };
    auto addShStr = [&](std::string_view s) -> std::uint32_t
    {
        const std::uint32_t off = static_cast<std::uint32_t>(shstrtab.size());
        shstrtab.insert(shstrtab.end(), s.begin(), s.end());
        shstrtab.push_back(0);
        return off;
    };

    struct OutShdr
    {
        std::uint32_t Name = 0;
        std::uint32_t Type = 0;
        std::uint64_t Flags = 0;
        std::uint64_t Addr = 0;
        std::uint64_t Offset = 0;
        std::uint64_t Size = 0;
        std::uint64_t Align = 1;
    };
    std::vector<OutShdr> shdrs(1); // SHT_NULL
    shdrs.push_back(OutShdr{ addShStr(".text"), kShtProgbits, kShfAlloc | kShfExecInstr, textVaddr, textFileOff, textBytes.size(), 16 });
    if (!rodataBytes.empty())
    {
        shdrs.push_back(OutShdr{ addShStr(".rodata"), kShtProgbits, kShfAlloc, rodataVaddr, rodataFileOff, rodataBytes.size(), 16 });
    }
    if (!dataBytes.empty())
    {
        shdrs.push_back(OutShdr{ addShStr(".data"), kShtProgbits, kShfAlloc | kShfWrite, dataVaddr, dataFileOff, dataBytes.size(), 16 });
    }
    if (bssSize > 0)
    {
        shdrs.push_back(OutShdr{ addShStr(".bss"), kShtNobits, kShfAlloc | kShfWrite, bssVaddr, rwFileEnd, bssSize, 16 });
    }
    const std::uint16_t shstrIdx = static_cast<std::uint16_t>(shdrs.size());
    const std::uint64_t shstrFileOff = alignUp64(hasRw ? rwFileEnd : rxEndFileOff, 8ull);
    shdrs.push_back(OutShdr{ addShStr(".shstrtab"), kShtStrtab, 0, 0, shstrFileOff, shstrtab.size(), 1 });

    const std::uint64_t shoff = alignUp64(shstrFileOff + shstrtab.size(), 8ull);
    const std::uint64_t totalFileSize = shoff + shdrs.size() * 64ull;
    std::vector<std::uint8_t> image(static_cast<std::size_t>(totalFileSize), 0);

    // Elf64_Ehdr
    image[0] = 0x7F; image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
    image[4] = 2; image[5] = 1; image[6] = 1; // ELFCLASS64, ELFDATA2LSB, EV_CURRENT
    Write16(image, 16, kEtExec);
    Write16(image, 18, kEmX86_64);
    Write32(image, 20, 1u);
    Write64(image, 24, textVaddr + entryIt->second.Offset); // e_entry
    Write64(image, 32, 64ull); // e_phoff
    Write64(image, 40, shoff); // e_shoff
    Write16(image, 52, 64u);   // e_ehsize
    Write16(image, 54, 56u);   // e_phentsize
    Write16(image, 56, hasRw ? 2u : 1u); // e_phnum
    Write16(image, 58, 64u);   // e_shentsize
    Write16(image, 60, static_cast<std::uint16_t>(shdrs.size()));
    Write16(image, 62, shstrIdx);

    auto writePhdr = [&](std::size_t idx, std::uint32_t flags, std::uint64_t offset, std::uint64_t vaddr, std::uint64_t filesz, std::uint64_t memsz)
    {
        const std::size_t off = 64 + idx * 56;
        Write32(image, off + 0, 1u); // PT_LOAD
        Write32(image, off + 4, flags);
        Write64(image, off + 8, offset);
        Write64(image, off + 16, vaddr);
        Write64(image, off + 24, vaddr);
        Write64(image, off + 32, filesz);
        Write64(image, off + 40, memsz);
        Write64(image, off + 48, kPageSize);
    };

    writePhdr(0, 5u /* PF_R | PF_X */, 0ull, kElfBase, rxEndFileOff, rxEndFileOff);
    if (hasRw)
    {
        const std::uint64_t rwMemSize = (bssVaddr + bssSize) - dataVaddr;
        writePhdr(1, 6u /* PF_R | PF_W */, dataFileOff, dataVaddr, dataBytes.size(), rwMemSize);
    }

    if (!textBytes.empty()) std::memcpy(image.data() + textFileOff, textBytes.data(), textBytes.size());
    if (!rodataBytes.empty()) std::memcpy(image.data() + rodataFileOff, rodataBytes.data(), rodataBytes.size());
    if (!dataBytes.empty()) std::memcpy(image.data() + dataFileOff, dataBytes.data(), dataBytes.size());
    std::memcpy(image.data() + shstrFileOff, shstrtab.data(), shstrtab.size());

    for (std::size_t i = 0; i < shdrs.size(); ++i)
    {
        const std::size_t off = static_cast<std::size_t>(shoff) + i * 64;
        Write32(image, off + 0, shdrs[i].Name);
        Write32(image, off + 4, shdrs[i].Type);
        Write64(image, off + 8, shdrs[i].Flags);
        Write64(image, off + 16, shdrs[i].Addr);
        Write64(image, off + 24, shdrs[i].Offset);
        Write64(image, off + 32, shdrs[i].Size);
        Write64(image, off + 48, shdrs[i].Align);
    }

    std::ofstream out(request.Output, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        WriteLog(request.LogPath, "could not open output '" + request.Output.string() + "'.\n");
        return 1;
    }
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    if (!out)
    {
        WriteLog(request.LogPath, "could not write output '" + request.Output.string() + "'.\n");
        return 1;
    }

    return 0;
}

int LinkElf32(const LinkRequest& request)
{
    constexpr std::uint32_t kElfBase32 = 0x08048000u;
    constexpr std::uint32_t kPageSize = 0x1000u;
    constexpr std::uint16_t kEtRel = 1u;
    constexpr std::uint16_t kEtExec = 2u;
    constexpr std::uint16_t kEm386 = 3u; // EM_386
    constexpr std::uint32_t kShtProgbits = 1u;
    constexpr std::uint32_t kShtStrtab = 3u;
    constexpr std::uint32_t kShtNobits = 8u;
    constexpr std::uint32_t kShfWrite = 0x1u;
    constexpr std::uint32_t kShfAlloc = 0x2u;
    constexpr std::uint32_t kShfExecInstr = 0x4u;
    constexpr std::uint16_t kShnAbs = 0xFFF1u;
    constexpr std::uint16_t kShnCommon = 0xFFF2u;

    auto alignUp32 = [](std::uint32_t v, std::uint32_t a) -> std::uint32_t
    {
        return (v + a - 1u) & ~(a - 1u);
    };

    std::vector<ElfObject> objects;
    std::vector<std::string> objectNames;
    objects.reserve(request.Objects.size());

    for (const std::filesystem::path& path : request.Objects)
    {
        ElfObject obj;
        std::string err;
        if (!ReadElfObjectFile(path, obj, err))
        {
            WriteLog(request.LogPath, err + "\n");
            return 1;
        }
        if (obj.Type != kEtRel || obj.Machine != kEm386)
        {
            WriteLog(request.LogPath, "ELF object '" + path.string() + "' is not relocatable i386.\n");
            return 1;
        }
        objects.push_back(std::move(obj));
        objectNames.push_back(path.filename().string());
    }

    std::vector<std::uint8_t> textBytes;
    std::vector<std::uint8_t> rodataBytes;
    std::vector<std::uint8_t> dataBytes;
    std::uint32_t bssSize = 0;

    auto appendTo = [&](std::vector<std::uint8_t>& buf, const std::vector<std::uint8_t>& src, std::uint32_t size, std::uint32_t align) -> std::uint32_t
    {
        const std::uint32_t a = std::max<std::uint32_t>(align, 16u);
        const std::uint32_t off = alignUp32(static_cast<std::uint32_t>(buf.size()), a);
        buf.resize(static_cast<std::size_t>(off), 0);
        buf.insert(buf.end(), src.begin(), src.end());
        if (size > src.size()) buf.resize(static_cast<std::size_t>(off + size), 0);
        return off;
    };

    std::vector<std::vector<PlacedSection>> placements(objects.size());
    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const ElfObject& obj = objects[oi];
        placements[oi].resize(obj.Sections.size());
        for (std::size_t si = 0; si < obj.Sections.size(); ++si)
        {
            const ElfObjSection& sec = obj.Sections[si];
            if ((sec.Flags & kShfAlloc) == 0) continue;

            if (sec.Name == ".pdata" || sec.Name.starts_with(".pdata.") ||
                sec.Name == ".xdata" || sec.Name.starts_with(".xdata.") ||
                sec.Name.starts_with(".eh_frame"))
            {
                placements[oi][si] = PlacedSection{ Bucket::Ignore, 0 };
                continue;
            }

            if (sec.Type == kShtNobits)
            {
                const std::uint32_t a = std::max<std::uint32_t>(static_cast<std::uint32_t>(sec.Align), 16u);
                const std::uint32_t off = alignUp32(bssSize, a);
                placements[oi][si] = PlacedSection{ Bucket::Bss, off };
                bssSize = off + static_cast<std::uint32_t>(sec.Size);
            }
            else if ((sec.Flags & kShfExecInstr) != 0)
            {
                placements[oi][si] = PlacedSection{ Bucket::Text, appendTo(textBytes, sec.Data, static_cast<std::uint32_t>(sec.Size), static_cast<std::uint32_t>(sec.Align)) };
            }
            else if ((sec.Flags & kShfWrite) != 0)
            {
                placements[oi][si] = PlacedSection{ Bucket::Data, appendTo(dataBytes, sec.Data, static_cast<std::uint32_t>(sec.Size), static_cast<std::uint32_t>(sec.Align)) };
            }
            else
            {
                placements[oi][si] = PlacedSection{ Bucket::RData, appendTo(rodataBytes, sec.Data, static_cast<std::uint32_t>(sec.Size), static_cast<std::uint32_t>(sec.Align)) };
            }
        }
    }

    struct ElfResolved
    {
        bool IsAbsolute = false;
        Bucket Sec = Bucket::Text;
        std::uint32_t Offset = 0;
        bool IsWeak = false;
    };
    std::unordered_map<std::string, ElfResolved> globals;

    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const ElfObject& obj = objects[oi];
        for (const ElfObjSymbol& sym : obj.Symbols)
        {
            if (sym.Bind == 0 || sym.Name.empty()) continue;

            if (sym.SectionIndex == kShnCommon)
            {
                if (!globals.contains(sym.Name))
                {
                    const std::uint32_t off = alignUp32(bssSize, 16u);
                    bssSize = off + sym.Size;
                    globals.emplace(sym.Name, ElfResolved{ false, Bucket::Bss, off, sym.Bind == 2 });
                }
                continue;
            }

            if (sym.SectionIndex == 0) continue;

            ElfResolved res;
            res.IsWeak = (sym.Bind == 2);
            if (sym.SectionIndex == kShnAbs)
            {
                res.IsAbsolute = true;
                res.Offset = static_cast<std::uint32_t>(sym.Value);
            }
            else if (sym.SectionIndex < obj.Sections.size())
            {
                const PlacedSection& placed = placements[oi][sym.SectionIndex];
                if (placed.Kind == Bucket::Ignore) continue;
                res.Sec = placed.Kind;
                res.Offset = placed.OffsetInBucket + static_cast<std::uint32_t>(sym.Value);
            }
            else
            {
                continue;
            }

            auto it = globals.find(sym.Name);
            if (it == globals.end())
            {
                globals.emplace(sym.Name, res);
            }
            else if (it->second.IsWeak && !res.IsWeak)
            {
                it->second = res;
            }
            else if (!it->second.IsWeak && !res.IsWeak)
            {
                WriteLog(request.LogPath, "duplicate ELF symbol '" + sym.Name + "' in " + objectNames[oi] + ".\n");
                return 1;
            }
        }
    }

    const auto entryIt = globals.find(request.Entry);
    if (entryIt == globals.end() || entryIt->second.IsAbsolute || entryIt->second.Sec != Bucket::Text)
    {
        WriteLog(request.LogPath, "ELF entry symbol '" + request.Entry + "' not found in .text.\n");
        return 1;
    }

    const std::uint32_t textFileOff = kPageSize;
    const std::uint32_t textVaddr = kElfBase32 + textFileOff;
    const std::uint32_t rodataFileOff = alignUp32(textFileOff + static_cast<std::uint32_t>(textBytes.size()), 16u);
    const std::uint32_t rodataVaddr = kElfBase32 + rodataFileOff;
    const std::uint32_t rxEndFileOff = rodataFileOff + static_cast<std::uint32_t>(rodataBytes.size());

    const bool hasRw = !dataBytes.empty() || bssSize > 0;
    const std::uint32_t dataFileOff = alignUp32(rxEndFileOff, kPageSize);
    const std::uint32_t dataVaddr = kElfBase32 + dataFileOff + kPageSize;
    const std::uint32_t bssVaddr = dataVaddr + alignUp32(static_cast<std::uint32_t>(dataBytes.size()), 16u);
    const std::uint32_t rwFileEnd = dataFileOff + static_cast<std::uint32_t>(dataBytes.size());

    auto bucketVaddr = [&](Bucket b) -> std::uint32_t
    {
        switch (b)
        {
            case Bucket::Text: return textVaddr;
            case Bucket::RData: return rodataVaddr;
            case Bucket::Data: return dataVaddr;
            case Bucket::Bss: return bssVaddr;
            default: return 0;
        }
    };

    auto bucketBuf = [&](Bucket b) -> std::vector<std::uint8_t>*
    {
        switch (b)
        {
            case Bucket::Text: return &textBytes;
            case Bucket::RData: return &rodataBytes;
            case Bucket::Data: return &dataBytes;
            default: return nullptr;
        }
    };

    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const ElfObject& obj = objects[oi];
        for (std::size_t si = 0; si < obj.Sections.size(); ++si)
        {
            const PlacedSection& placed = placements[oi][si];
            if (placed.Kind == Bucket::Ignore || placed.Kind == Bucket::Bss) continue;

            std::vector<std::uint8_t>* buf = bucketBuf(placed.Kind);
            if (!buf) continue;

            for (const ElfObjRelocation& rel : obj.Sections[si].Relocations)
            {
                if (rel.SymbolIndex >= obj.Symbols.size())
                {
                    WriteLog(request.LogPath, "invalid ELF relocation symbol index in " + objectNames[oi] + ".\n");
                    return 1;
                }

                const ElfObjSymbol& sym = obj.Symbols[rel.SymbolIndex];
                std::uint32_t targetVaddr = 0;

                if (sym.Bind == 0)
                {
                    if (sym.SectionIndex == kShnAbs)
                    {
                        targetVaddr = static_cast<std::uint32_t>(sym.Value);
                    }
                    else if (sym.SectionIndex < obj.Sections.size() &&
                             placements[oi][sym.SectionIndex].Kind != Bucket::Ignore)
                    {
                        const PlacedSection& targetPlaced = placements[oi][sym.SectionIndex];
                        targetVaddr = bucketVaddr(targetPlaced.Kind) + targetPlaced.OffsetInBucket + static_cast<std::uint32_t>(sym.Value);
                    }
                    else
                    {
                        WriteLog(request.LogPath, "invalid local ELF symbol '" + sym.Name + "' in " + objectNames[oi] + ".\n");
                        return 1;
                    }
                }
                else
                {
                    const auto git = globals.find(sym.Name);
                    if (git == globals.end())
                    {
                        WriteLog(request.LogPath, "undefined ELF symbol '" + sym.Name + "' referenced by " + objectNames[oi] + ".\n");
                        return 1;
                    }
                    targetVaddr = git->second.IsAbsolute
                        ? git->second.Offset
                        : bucketVaddr(git->second.Sec) + git->second.Offset;
                }

                const std::uint32_t locOff = placed.OffsetInBucket + static_cast<std::uint32_t>(rel.Offset);
                const std::uint32_t locVaddr = bucketVaddr(placed.Kind) + locOff;
                if (static_cast<std::size_t>(locOff) + 4 > buf->size())
                {
                    WriteLog(request.LogPath, "ELF relocation out of bounds in " + objectNames[oi] + ".\n");
                    return 1;
                }
                const std::int32_t addend = static_cast<std::int32_t>((*buf)[locOff]) |
                    (static_cast<std::int32_t>((*buf)[locOff + 1]) << 8) |
                    (static_cast<std::int32_t>((*buf)[locOff + 2]) << 16) |
                    (static_cast<std::int32_t>((*buf)[locOff + 3]) << 24);
                const std::int32_t val = static_cast<std::int32_t>(targetVaddr) + addend;

                switch (rel.Type)
                {
                    case 1:
                        if (locOff + 4 <= buf->size()) Write32(*buf, locOff, static_cast<std::uint32_t>(val));
                        break;
                    case 2:
                    {
                        const std::int32_t pcRel = val - static_cast<std::int32_t>(locVaddr);
                        if (locOff + 4 <= buf->size()) Write32(*buf, locOff, static_cast<std::uint32_t>(pcRel));
                        break;
                    }
                    case 4:
                    {
                        const std::int32_t pcRel = val - static_cast<std::int32_t>(locVaddr);
                        if (locOff + 4 <= buf->size()) Write32(*buf, locOff, static_cast<std::uint32_t>(pcRel));
                        break;
                    }
                    default:
                        WriteLog(request.LogPath, "unsupported ELF relocation type " + std::to_string(rel.Type) + ".\n");
                        return 1;
                }
            }
        }
    }

    std::vector<std::uint8_t> shstrtab = { 0 };
    auto addShStr = [&](std::string_view s) -> std::uint32_t
    {
        const std::uint32_t off = static_cast<std::uint32_t>(shstrtab.size());
        shstrtab.insert(shstrtab.end(), s.begin(), s.end());
        shstrtab.push_back(0);
        return off;
    };

    struct OutShdr
    {
        std::uint32_t Name = 0;
        std::uint32_t Type = 0;
        std::uint32_t Flags = 0;
        std::uint32_t Addr = 0;
        std::uint32_t Offset = 0;
        std::uint32_t Size = 0;
        std::uint32_t Link = 0;
        std::uint32_t Info = 0;
        std::uint32_t Align = 1;
        std::uint32_t EntSize = 0;
    };
    std::vector<OutShdr> shdrs(1);
    shdrs.push_back(OutShdr{ addShStr(".text"), kShtProgbits, kShfAlloc | kShfExecInstr, textVaddr, textFileOff, static_cast<std::uint32_t>(textBytes.size()), 0, 0, 16, 0 });
    if (!rodataBytes.empty())
    {
        shdrs.push_back(OutShdr{ addShStr(".rodata"), kShtProgbits, kShfAlloc, rodataVaddr, rodataFileOff, static_cast<std::uint32_t>(rodataBytes.size()), 0, 0, 16, 0 });
    }
    if (!dataBytes.empty())
    {
        shdrs.push_back(OutShdr{ addShStr(".data"), kShtProgbits, kShfAlloc | kShfWrite, dataVaddr, dataFileOff, static_cast<std::uint32_t>(dataBytes.size()), 0, 0, 16, 0 });
    }
    if (bssSize > 0)
    {
        shdrs.push_back(OutShdr{ addShStr(".bss"), kShtNobits, kShfAlloc | kShfWrite, bssVaddr, rwFileEnd, bssSize, 0, 0, 16, 0 });
    }
    const std::uint16_t shstrIdx = static_cast<std::uint16_t>(shdrs.size());
    const std::uint32_t shstrFileOff = alignUp32(hasRw ? rwFileEnd : rxEndFileOff, 8u);
    shdrs.push_back(OutShdr{ addShStr(".shstrtab"), kShtStrtab, 0, 0, shstrFileOff, static_cast<std::uint32_t>(shstrtab.size()), 0, 0, 1, 0 });

    const std::uint32_t shoff = alignUp32(shstrFileOff + static_cast<std::uint32_t>(shstrtab.size()), 8u);
    const std::uint32_t totalFileSize = shoff + shdrs.size() * 40u;
    std::vector<std::uint8_t> image(static_cast<std::size_t>(totalFileSize), 0);

    image[0] = 0x7F; image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
    image[4] = 1; image[5] = 1; image[6] = 1;
    Write16(image, 16, kEtExec);
    Write16(image, 18, kEm386);
    Write32(image, 20, 1u);
    Write32(image, 24, textVaddr + entryIt->second.Offset);
    Write32(image, 28, 52u);
    Write32(image, 32, shoff);
    Write32(image, 36, 0u); // e_flags
    Write16(image, 40, 52u); // e_ehsize
    Write16(image, 42, 32u); // e_phentsize
    Write16(image, 44, hasRw ? 2u : 1u); // e_phnum
    Write16(image, 46, 40u); // e_shentsize
    Write16(image, 48, static_cast<std::uint16_t>(shdrs.size())); // e_shnum
    Write16(image, 50, shstrIdx); // e_shstrndx

    auto writePhdr = [&](std::size_t idx, std::uint32_t flags, std::uint32_t offset, std::uint32_t vaddr, std::uint32_t filesz, std::uint32_t memsz)
    {
        const std::size_t off = 52 + idx * 32;
        Write32(image, off + 0, 1u);
        Write32(image, off + 4, offset);
        Write32(image, off + 8, vaddr);
        Write32(image, off + 12, vaddr);
        Write32(image, off + 16, filesz);
        Write32(image, off + 20, memsz);
        Write32(image, off + 24, flags);
        Write32(image, off + 28, kPageSize);
    };

    writePhdr(0, 5u, 0u, kElfBase32, rxEndFileOff, rxEndFileOff);
    if (hasRw)
    {
        const std::uint32_t rwMemSize = (bssVaddr + bssSize) - dataVaddr;
        writePhdr(1, 6u, dataFileOff, dataVaddr, static_cast<std::uint32_t>(dataBytes.size()), rwMemSize);
    }

    if (!textBytes.empty()) std::memcpy(image.data() + textFileOff, textBytes.data(), textBytes.size());
    if (!rodataBytes.empty()) std::memcpy(image.data() + rodataFileOff, rodataBytes.data(), rodataBytes.size());
    if (!dataBytes.empty()) std::memcpy(image.data() + dataFileOff, dataBytes.data(), dataBytes.size());
    std::memcpy(image.data() + shstrFileOff, shstrtab.data(), shstrtab.size());

    for (std::size_t i = 0; i < shdrs.size(); ++i)
    {
        const std::size_t off = static_cast<std::size_t>(shoff) + i * 40;
        Write32(image, off + 0, shdrs[i].Name);
        Write32(image, off + 4, shdrs[i].Type);
        Write32(image, off + 8, shdrs[i].Flags);
        Write32(image, off + 12, shdrs[i].Addr);
        Write32(image, off + 16, shdrs[i].Offset);
        Write32(image, off + 20, shdrs[i].Size);
        Write32(image, off + 24, shdrs[i].Link);
        Write32(image, off + 28, shdrs[i].Info);
        Write32(image, off + 32, shdrs[i].Align);
        Write32(image, off + 36, shdrs[i].EntSize);
    }

    std::ofstream out(request.Output, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        WriteLog(request.LogPath, "could not open output '" + request.Output.string() + "'.\n");
        return 1;
    }
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    if (!out)
    {
        WriteLog(request.LogPath, "could not write output '" + request.Output.string() + "'.\n");
        return 1;
    }

    return 0;
}
} // namespace

int BuiltinLinker::Link(const LinkRequest& request)
{
    // Bibliotecas estáticas: escreve um arquivo ar (.a) simples contendo os
    // objetos COFF. O formato ar e direto: magic global seguido de membros,
    // cada um com cabecalho de 60 bytes mais o conteudo alinhado a 2 bytes.
    if (request.CreateArchive)
    {
        std::ofstream out(request.Output, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            WriteLog(request.LogPath, "could not open output '" + request.Output.string() + "'.\n");
            return 1;
        }

        const std::string magic = "!<arch>\n";
        out.write(magic.data(), static_cast<std::streamsize>(magic.size()));

        for (const std::filesystem::path& path : request.Objects)
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
            {
                WriteLog(request.LogPath, "could not read object '" + path.string() + "'.\n");
                return 1;
            }
            std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)),
                                           std::istreambuf_iterator<char>());

            std::string name = path.filename().string();
            // Cabecalho de membro ar (60 bytes).
            char hdr[60] = {};
            std::memcpy(hdr, name.c_str(), std::min<std::size_t>(name.size(), 15));
            // Timestamp, uid, gid, modo, tamanho: todos em ASCII, espacados.
            std::snprintf(hdr + 16, 12, "%-11u", 0u);
            std::snprintf(hdr + 28, 6, "%-5u", 0u);
            std::snprintf(hdr + 34, 6, "%-5u", 0u);
            std::snprintf(hdr + 40, 8, "%-7o ", 0644u);
            std::snprintf(hdr + 48, 10, "%-10zu", data.size());
            hdr[58] = '`';
            hdr[59] = '\n';

            out.write(hdr, 60);
            out.write(reinterpret_cast<const char*>(data.data()),
                      static_cast<std::streamsize>(data.size()));

            // Alinhamento de 2 bytes.
            if (data.size() % 2 != 0)
            {
                const char pad = '\n';
                out.write(&pad, 1);
            }
        }

        return 0;
    }

    if (request.Target == TargetFormat::Elf)
    {
        if (request.Arch == Architecture::X86_64)
        {
            return LinkElf64(request);
        }
        if (request.Arch == Architecture::X86)
        {
            return LinkElf32(request);
        }
        WriteLog(request.LogPath,
            std::string("builtin linker does not support architecture '") +
            (request.Arch == Architecture::X86 ? "x86" : "unknown") +
            "' for ELF targets.\n");
        return 1;
    }

    const bool is64 = request.Arch == Architecture::X86_64;
    const std::uint16_t expectedMachine = is64 ? kCoffMachineAmd64 : kCoffMachineI386;
    const std::uint64_t imageBase = is64
        ? kImageBase64
        : static_cast<std::uint64_t>(kImageBase32);

    std::vector<CoffObject> objects;
    std::vector<std::string> objectNames;
    objects.reserve(request.Objects.size() + 1);

    for (const std::filesystem::path& path : request.Objects)
    {
        CoffObject obj;
        std::string err;
        if (!ReadCoffObjectFile(path, obj, err))
        {
            WriteLog(request.LogPath, err + "\n");
            return 1;
        }
        if (obj.Machine != expectedMachine)
        {
            WriteLog(request.LogPath,
                "COFF object '" + path.string() + "' has machine " + MachineName(obj.Machine) +
                " but target " + (is64 ? "x86_64-windows-pe requires AMD64 (0x8664)." : "x86-windows-pe requires I386 (0x014C).") + "\n");
            return 1;
        }
        objects.push_back(std::move(obj));
        objectNames.push_back(path.filename().string());
    }

    // 1. Merge sections into Text / RData / Data / Bss buckets.
    std::vector<std::uint8_t> textBytes;
    std::vector<std::uint8_t> rdataBytes;
    std::vector<std::uint8_t> dataBytes;
    std::uint32_t bssSize = 0;

    std::vector<std::vector<PlacedSection>> placements(objects.size());

    auto appendTo = [](std::vector<std::uint8_t>& buf, const std::vector<std::uint8_t>& src, std::uint32_t vsize) -> std::uint32_t
    {
        const std::uint32_t aligned = AlignUp(static_cast<std::uint32_t>(buf.size()), 16u);
        buf.resize(aligned, 0);
        buf.insert(buf.end(), src.begin(), src.end());
        if (vsize > src.size())
        {
            buf.resize(aligned + vsize, 0);
        }
        return aligned;
    };

    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const CoffObject& obj = objects[oi];
        placements[oi].resize(obj.Sections.size());

        for (std::size_t si = 0; si < obj.Sections.size(); ++si)
        {
            const CoffObjSection& sec = obj.Sections[si];
            const Bucket b = ClassifySection(sec);
            placements[oi][si].Kind = b;

            switch (b)
            {
                case Bucket::Text:
                    placements[oi][si].OffsetInBucket = appendTo(textBytes, sec.Data, sec.VirtualSize);
                    break;
                case Bucket::RData:
                    placements[oi][si].OffsetInBucket = appendTo(rdataBytes, sec.Data, sec.VirtualSize);
                    break;
                case Bucket::Data:
                    placements[oi][si].OffsetInBucket = appendTo(dataBytes, sec.Data, sec.VirtualSize);
                    break;
                case Bucket::Bss:
                {
                    const std::uint32_t aligned = AlignUp(bssSize, 16u);
                    placements[oi][si].OffsetInBucket = aligned;
                    bssSize = aligned + sec.VirtualSize;
                    break;
                }
                case Bucket::Ignore:
                    break;
            }
        }
    }

    // 2. Collect global symbols (strong + weak + common).
    std::unordered_map<std::string, ResolvedTarget> globals;
    struct WeakRef
    {
        std::string Name;
        std::size_t ObjIndex = 0;
        std::uint32_t DefaultSymIndex = 0;
    };
    std::vector<WeakRef> weakRefs;

    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const CoffObject& obj = objects[oi];
        for (std::size_t si = 0; si < obj.Symbols.size(); ++si)
        {
            const CoffObjSymbol& sym = obj.Symbols[si];
            if (!sym.IsValid) continue;

            if (sym.StorageClass == 105)
            {
                weakRefs.push_back(WeakRef{ sym.Name, oi, sym.WeakDefaultSymbol });
                continue;
            }

            if (sym.StorageClass != 2) continue;

            if (sym.SectionNumber == 0 && sym.Value > 0)
            {
                // COMMON symbol
                if (!globals.contains(sym.Name))
                {
                    const std::uint32_t aligned = AlignUp(bssSize, 16u);
                    bssSize = aligned + sym.Value;
                    globals.emplace(sym.Name, ResolvedTarget{ ResolvedTarget::Type::Section, Bucket::Bss, aligned, 0 });
                }
                continue;
            }

            if (sym.SectionNumber > 0)
            {
                const std::size_t secIdx = static_cast<std::size_t>(sym.SectionNumber - 1);
                if (secIdx >= obj.Sections.size()) continue;

                const PlacedSection& placed = placements[oi][secIdx];
                if (placed.Kind == Bucket::Ignore) continue;

                const bool isComdat = (obj.Sections[secIdx].Characteristics & kScnLnkComdat) != 0;
                ResolvedTarget target{ ResolvedTarget::Type::Section, placed.Kind, placed.OffsetInBucket + sym.Value, 0 };
                auto [it, inserted] = globals.emplace(sym.Name, target);
                if (!inserted && !isComdat)
                {
                    WriteLog(request.LogPath, "duplicate symbol '" + sym.Name + "' in " + objectNames[oi] + ".\n");
                    return 1;
                }
            }
            else if (sym.SectionNumber == -1)
            {
                globals.emplace(sym.Name, ResolvedTarget{ ResolvedTarget::Type::Absolute, Bucket::Text, sym.Value, 0 });
            }
        }
    }

    for (const WeakRef& weak : weakRefs)
    {
        if (globals.contains(weak.Name)) continue;
        const CoffObject& obj = objects[weak.ObjIndex];
        if (weak.DefaultSymIndex >= obj.Symbols.size()) continue;
        const CoffObjSymbol& def = obj.Symbols[weak.DefaultSymIndex];
        if (!def.IsValid) continue;
        const auto it = globals.find(def.Name);
        if (it != globals.end())
        {
            globals.emplace(weak.Name, it->second);
        }
    }

    // 3. Load .def export tables for kernel32 + requested libraries.
    std::unordered_map<std::string, std::string> exportToDll;
    if (!request.TccRuntimeDir.empty())
    {
        const std::filesystem::path defDir = request.TccRuntimeDir / "lib";
        LoadDefFile(defDir / "kernel32.def", "kernel32.dll", exportToDll);
        LoadDefFile(defDir / "msvcrt.def", "msvcrt.dll", exportToDll);
        for (const std::string& lib : request.Libraries)
        {
            const std::string base = StripLibSuffix(lib);
            if (!base.empty())
            {
                LoadDefFile(defDir / (base + ".def"), base + ".dll", exportToDll);
            }
        }
    }

    // 4. Resolve all relocation symbol references and collect needed DLL imports.
    struct ImportEntry
    {
        std::string Dll;
        std::string Symbol;            // nome exportado (sem decoracao) usado em hint/name
        std::uint32_t ThunkOffset = 0; // offset in .text
        std::uint32_t IatRva = 0;
    };
    std::vector<ImportEntry> imports;
    std::unordered_map<std::string, std::size_t> importIndexBySym;

    auto lookupExport = [&](const std::string& symbolName, std::string& outExport, std::string& outDll) -> bool
    {
        auto exact = exportToDll.find(symbolName);
        if (exact != exportToDll.end())
        {
            outExport = exact->first;
            outDll = exact->second;
            return true;
        }
        if (is64)
        {
            return false;
        }
        // x86: objetos COFF referenciam simbolos decorados; os .def listam
        // o nome exportado sem decoracao (ex.: _ExitProcess@4 -> ExitProcess).
        for (const std::string& candidate : ImportNameCandidatesX86(symbolName))
        {
            auto it = exportToDll.find(candidate);
            if (it != exportToDll.end())
            {
                outExport = it->first;
                outDll = it->second;
                return true;
            }
        }
        return false;
    };

    auto getOrCreateImport = [&](const std::string& exportName, const std::string& dllName) -> std::size_t
    {
        const std::string key = dllName + "!" + exportName;
        auto it = importIndexBySym.find(key);
        if (it != importIndexBySym.end()) return it->second;

        const std::size_t idx = imports.size();
        ImportEntry entry;
        entry.Dll = dllName;
        entry.Symbol = exportName;
        entry.ThunkOffset = static_cast<std::uint32_t>(textBytes.size());
        // Thunk de 6 bytes: PE32+ FF 25 disp32 (jmp qword [rip+disp32]);
        // PE32 FF 25 imm32 (jmp dword [abs32], endereco absoluto do IAT).
        textBytes.insert(textBytes.end(), { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 });
        imports.push_back(std::move(entry));
        importIndexBySym.emplace(key, idx);
        return idx;
    };

    auto resolveSymbol = [&](const CoffObject& obj, std::size_t oi, std::uint32_t symIdx, ResolvedTarget& out, std::string& err) -> bool
    {
        if (symIdx >= obj.Symbols.size() || !obj.Symbols[symIdx].IsValid)
        {
            err = "invalid relocation symbol index in " + objectNames[oi] + ".";
            return false;
        }

        const CoffObjSymbol& sym = obj.Symbols[symIdx];
        if (sym.StorageClass == 3 || (sym.SectionNumber > 0 && sym.StorageClass != 2))
        {
            if (sym.SectionNumber <= 0)
            {
                err = "invalid static symbol '" + sym.Name + "' in " + objectNames[oi] + ".";
                return false;
            }
            const std::size_t secIdx = static_cast<std::size_t>(sym.SectionNumber - 1);
            const PlacedSection& placed = placements[oi][secIdx];
            out = ResolvedTarget{ ResolvedTarget::Type::Section, placed.Kind, placed.OffsetInBucket + sym.Value, 0 };
            return true;
        }

        const auto git = globals.find(sym.Name);
        if (git != globals.end())
        {
            out = git->second;
            return true;
        }

        if (sym.Name.starts_with("__imp_"))
        {
            const std::string baseName = sym.Name.substr(6);
            std::string exportName;
            std::string dllName;
            if (lookupExport(baseName, exportName, dllName))
            {
                const std::size_t impIdx = getOrCreateImport(exportName, dllName);
                out = ResolvedTarget{ ResolvedTarget::Type::ImportSlot, Bucket::Text, 0, impIdx };
                return true;
            }
        }

        {
            std::string exportName;
            std::string dllName;
            if (lookupExport(sym.Name, exportName, dllName))
            {
                const std::size_t impIdx = getOrCreateImport(exportName, dllName);
                out = ResolvedTarget{ ResolvedTarget::Type::ImportThunk, Bucket::Text, imports[impIdx].ThunkOffset, impIdx };
                return true;
            }
        }

        err = "undefined symbol '" + sym.Name + "' referenced by " + objectNames[oi] + ".";
        return false;
    };

    struct PendingReloc
    {
        Bucket Sec = Bucket::Text;
        std::uint32_t Offset = 0;
        std::uint16_t Type = 0;
        ResolvedTarget Target;
    };
    std::vector<PendingReloc> pendingRelocs;

    for (std::size_t oi = 0; oi < objects.size(); ++oi)
    {
        const CoffObject& obj = objects[oi];
        for (std::size_t si = 0; si < obj.Sections.size(); ++si)
        {
            const PlacedSection& placed = placements[oi][si];
            if (placed.Kind == Bucket::Ignore || placed.Kind == Bucket::Bss) continue;

            for (const CoffObjRelocation& rel : obj.Sections[si].Relocations)
            {
                ResolvedTarget target;
                std::string err;
                if (!resolveSymbol(obj, oi, rel.SymbolIndex, target, err))
                {
                    WriteLog(request.LogPath, err + "\n");
                    return 1;
                }
                pendingRelocs.push_back(PendingReloc{ placed.Kind, placed.OffsetInBucket + rel.VirtualAddress, rel.Type, target });
            }
        }
    }

    const auto entryIt = globals.find(request.Entry);
    if (entryIt == globals.end() || entryIt->second.Sec != Bucket::Text)
    {
        WriteLog(request.LogPath, "entry symbol '" + request.Entry + "' not found in .text.\n");
        return 1;
    }

    // 5. Build .idata section (grouped by DLL).
    std::vector<std::uint8_t> idataBytes;
    std::uint32_t iatOffsetInIdata = 0;
    std::uint32_t iatTotalSize = 0;

    // 6. Compute section RVAs and file layout.
    struct PeSectionInfo
    {
        std::string Name;
        std::uint32_t Rva = 0;
        std::uint32_t VirtualSize = 0;
        std::uint32_t RawOffset = 0;
        std::uint32_t RawSize = 0;
        std::uint32_t Characteristics = 0;
        const std::vector<std::uint8_t>* Bytes = nullptr;
    };

    std::uint32_t nextRva = kSectionAlignment;
    std::uint32_t nextFileOff = kHeaderSize;
    std::vector<PeSectionInfo> peSections;

    auto addPeSection = [&](std::string name, std::uint32_t vsize, const std::vector<std::uint8_t>* bytes, std::uint32_t chars) -> std::uint32_t
    {
        PeSectionInfo info;
        info.Name = std::move(name);
        info.Rva = nextRva;
        info.VirtualSize = vsize;
        info.Characteristics = chars;
        info.Bytes = bytes;
        if (bytes != nullptr && !bytes->empty())
        {
            info.RawOffset = nextFileOff;
            info.RawSize = AlignUp(static_cast<std::uint32_t>(bytes->size()), kFileAlignment);
            nextFileOff += info.RawSize;
        }
        nextRva += AlignUp(std::max<std::uint32_t>(vsize, 1u), kSectionAlignment);
        peSections.push_back(info);
        return info.Rva;
    };

    const std::uint32_t textRva = addPeSection(".text", static_cast<std::uint32_t>(textBytes.size()), &textBytes,
        kScnCntCode | kScnMemExecute | kScnMemRead);

    const std::uint32_t rdataRva = !rdataBytes.empty()
        ? addPeSection(".rdata", static_cast<std::uint32_t>(rdataBytes.size()), &rdataBytes, kScnCntInitData | kScnMemRead)
        : 0;

    const std::uint32_t dataRva = !dataBytes.empty()
        ? addPeSection(".data", static_cast<std::uint32_t>(dataBytes.size()), &dataBytes, kScnCntInitData | kScnMemRead | kScnMemWrite)
        : 0;

    const std::uint32_t bssRva = bssSize > 0
        ? addPeSection(".bss", bssSize, nullptr, kScnCntUninitData | kScnMemRead | kScnMemWrite)
        : 0;

    std::uint32_t idataRva = 0;
    if (!imports.empty())
    {
        idataRva = nextRva;

        std::map<std::string, std::vector<std::size_t>> dllGroups;
        for (std::size_t i = 0; i < imports.size(); ++i)
        {
            dllGroups[imports[i].Dll].push_back(i);
        }

        const std::size_t numDlls = dllGroups.size();
        const std::uint32_t idtSize = static_cast<std::uint32_t>((numDlls + 1) * 20);
        const std::uint32_t entrySize = is64 ? 8u : 4u;
        std::size_t totalSlots = 0;
        for (const auto& [dll, list] : dllGroups) totalSlots += list.size() + 1;

        const std::uint32_t iltOffset = idtSize;
        const std::uint32_t iltSize = static_cast<std::uint32_t>(totalSlots * entrySize);
        iatOffsetInIdata = iltOffset + iltSize;
        iatTotalSize = iltSize;

        idataBytes.resize(iatOffsetInIdata + iatTotalSize, 0);

        std::size_t dllIdx = 0;
        std::size_t slotCursor = 0;
        for (const auto& [dll, list] : dllGroups)
        {
            const std::uint32_t descOff = static_cast<std::uint32_t>(dllIdx * 20);
            const std::uint32_t dllIltRva = idataRva + iltOffset + static_cast<std::uint32_t>(slotCursor * entrySize);
            const std::uint32_t dllIatRva = idataRva + iatOffsetInIdata + static_cast<std::uint32_t>(slotCursor * entrySize);

            const std::uint32_t dllNameOff = static_cast<std::uint32_t>(idataBytes.size());
            idataBytes.insert(idataBytes.end(), dll.begin(), dll.end());
            idataBytes.push_back(0);
            if ((idataBytes.size() & 1u) != 0) idataBytes.push_back(0);

            Write32(idataBytes, descOff + 0, dllIltRva);
            Write32(idataBytes, descOff + 12, idataRva + dllNameOff);
            Write32(idataBytes, descOff + 16, dllIatRva);

            for (std::size_t j = 0; j < list.size(); ++j)
            {
                const std::size_t impIdx = list[j];
                const std::string& sym = imports[impIdx].Symbol;
                const std::uint32_t hnOff = static_cast<std::uint32_t>(idataBytes.size());
                idataBytes.push_back(0);
                idataBytes.push_back(0);
                idataBytes.insert(idataBytes.end(), sym.begin(), sym.end());
                idataBytes.push_back(0);
                if ((idataBytes.size() & 1u) != 0) idataBytes.push_back(0);

                const std::uint64_t hnRva = static_cast<std::uint64_t>(idataRva + hnOff);
                const std::uint32_t iltEntryOff = iltOffset + static_cast<std::uint32_t>((slotCursor + j) * entrySize);
                const std::uint32_t iatEntryOff = iatOffsetInIdata + static_cast<std::uint32_t>((slotCursor + j) * entrySize);
                if (is64)
                {
                    Write64(idataBytes, iltEntryOff, hnRva);
                    Write64(idataBytes, iatEntryOff, hnRva);
                }
                else
                {
                    Write32(idataBytes, iltEntryOff, static_cast<std::uint32_t>(hnRva));
                    Write32(idataBytes, iatEntryOff, static_cast<std::uint32_t>(hnRva));
                }
                imports[impIdx].IatRva = idataRva + iatEntryOff;
            }

            slotCursor += list.size() + 1;
            ++dllIdx;
        }

        // Patch 6-byte IAT jump thunks in .text: FF 25 <disp32|imm32>.
        for (const ImportEntry& imp : imports)
        {
            const std::uint32_t thunkRva = textRva + imp.ThunkOffset;
            if (is64)
            {
                const std::int32_t disp = static_cast<std::int32_t>(imp.IatRva - (thunkRva + 6u));
                Write32(textBytes, imp.ThunkOffset + 2u, static_cast<std::uint32_t>(disp));
            }
            else
            {
                const std::uint64_t absolute = imageBase + imp.IatRva;
                if (absolute > 0xFFFFFFFFull)
                {
                    WriteLog(request.LogPath,
                        "PE32 import thunk address overflows 32 bits while linking '" + imp.Symbol + "'.\n");
                    return 1;
                }
                Write32(textBytes, imp.ThunkOffset + 2u, static_cast<std::uint32_t>(absolute));
            }
        }

        addPeSection(".idata", static_cast<std::uint32_t>(idataBytes.size()), &idataBytes,
            kScnCntInitData | kScnMemRead | kScnMemWrite);
    }

    const std::uint32_t sizeOfImage = nextRva;

    auto bucketRva = [&](Bucket b) -> std::uint32_t
    {
        switch (b)
        {
            case Bucket::Text: return textRva;
            case Bucket::RData: return rdataRva;
            case Bucket::Data: return dataRva;
            case Bucket::Bss: return bssRva;
            default: return 0;
        }
    };

    auto bucketBuffer = [&](Bucket b) -> std::vector<std::uint8_t>*
    {
        switch (b)
        {
            case Bucket::Text: return &textBytes;
            case Bucket::RData: return &rdataBytes;
            case Bucket::Data: return &dataBytes;
            default: return nullptr;
        }
    };

    // 7. Apply relocations.
    for (const PendingReloc& rel : pendingRelocs)
    {
        std::vector<std::uint8_t>* buf = bucketBuffer(rel.Sec);
        const std::size_t writeWidth = rel.Type == 0x0001 ? 8u : 4u;
        if (!buf || rel.Offset + writeWidth > buf->size())
        {
            WriteLog(request.LogPath,
                "COFF relocation at offset " + std::to_string(rel.Offset) +
                " is outside its section buffer.\n");
            return 1;
        }

        const std::uint32_t locRva = bucketRva(rel.Sec) + rel.Offset;
        std::uint64_t targetRva = 0;
        std::uint64_t targetVa = 0;

        switch (rel.Target.Kind)
        {
            case ResolvedTarget::Type::Section:
                targetRva = bucketRva(rel.Target.Sec) + rel.Target.Offset;
                targetVa = imageBase + targetRva;
                break;
            case ResolvedTarget::Type::ImportThunk:
                targetRva = textRva + imports[rel.Target.ImportIndex].ThunkOffset;
                targetVa = imageBase + targetRva;
                break;
            case ResolvedTarget::Type::ImportSlot:
                targetRva = imports[rel.Target.ImportIndex].IatRva;
                targetVa = imageBase + targetRva;
                break;
            case ResolvedTarget::Type::Absolute:
                targetRva = rel.Target.Offset;
                targetVa = rel.Target.Offset;
                break;
        }

        if (is64)
        {
            switch (rel.Type)
            {
                case 0x0001: // IMAGE_REL_AMD64_ADDR64
                    Write64(*buf, rel.Offset, Read64(buf->data() + rel.Offset) + targetVa);
                    break;
                case 0x0002: // IMAGE_REL_AMD64_ADDR32
                    Write32(*buf, rel.Offset, Read32(buf->data() + rel.Offset) + static_cast<std::uint32_t>(targetVa));
                    break;
                case 0x0003: // IMAGE_REL_AMD64_ADDR32NB
                    Write32(*buf, rel.Offset, Read32(buf->data() + rel.Offset) + static_cast<std::uint32_t>(targetRva));
                    break;
                case 0x0004: // IMAGE_REL_AMD64_REL32
                case 0x0005: // REL32_1
                case 0x0006: // REL32_2
                case 0x0007: // REL32_3
                case 0x0008: // REL32_4
                case 0x0009: // REL32_5
                {
                    const std::uint32_t extra = rel.Type - 0x0004u;
                    const std::int32_t addend = static_cast<std::int32_t>(Read32(buf->data() + rel.Offset));
                    const std::int64_t delta = static_cast<std::int64_t>(targetRva) -
                                               static_cast<std::int64_t>(locRva + 4u + extra);
                    Write32(*buf, rel.Offset, static_cast<std::uint32_t>(addend + static_cast<std::int32_t>(delta)));
                    break;
                }
                default:
                    WriteLog(request.LogPath, "unsupported COFF relocation type " + std::to_string(rel.Type) + ".\n");
                    return 1;
            }
            continue;
        }

        switch (rel.Type)
        {
            case 0x0000: // IMAGE_REL_I386_ABSOLUTE
                break;
            case 0x0006: // IMAGE_REL_I386_DIR32
            {
                const std::uint64_t addend = Read32(buf->data() + rel.Offset);
                const std::uint64_t value = addend + targetVa;
                if (targetVa > 0xFFFFFFFFull || value > 0xFFFFFFFFull)
                {
                    WriteLog(request.LogPath,
                        "PE32 relocation DIR32 overflows 32 bits (target VA 0x" + [&] {
                            std::ostringstream hex;
                            hex << std::hex << targetVa;
                            return hex.str();
                        }() + ").\n");
                    return 1;
                }
                Write32(*buf, rel.Offset, static_cast<std::uint32_t>(value));
                break;
            }
            case 0x0007: // IMAGE_REL_I386_DIR32NB
            {
                const std::uint64_t addend = Read32(buf->data() + rel.Offset);
                const std::uint64_t value = addend + targetRva;
                if (targetRva > 0xFFFFFFFFull || value > 0xFFFFFFFFull)
                {
                    WriteLog(request.LogPath,
                        "PE32 relocation DIR32NB overflows 32 bits (target RVA 0x" + [&] {
                            std::ostringstream hex;
                            hex << std::hex << targetRva;
                            return hex.str();
                        }() + ").\n");
                    return 1;
                }
                Write32(*buf, rel.Offset, static_cast<std::uint32_t>(value));
                break;
            }
            case 0x0014: // IMAGE_REL_I386_REL32
            {
                const std::int64_t addend = static_cast<std::int32_t>(Read32(buf->data() + rel.Offset));
                const std::int64_t delta = static_cast<std::int64_t>(targetRva) -
                                           static_cast<std::int64_t>(locRva + 4u);
                const std::int64_t value = addend + delta;
                if (value < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) ||
                    value > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()))
                {
                    WriteLog(request.LogPath,
                        "PE32 relocation REL32 overflows 32-bit signed displacement.\n");
                    return 1;
                }
                Write32(*buf, rel.Offset, static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));
                break;
            }
            default:
                WriteLog(request.LogPath,
                    "unsupported COFF relocation type " + std::to_string(rel.Type) + " for x86.\n");
                return 1;
        }
    }

    // 8. Assemble final PE32+ (x86_64) or PE32 (x86) image.
    std::vector<std::uint8_t> image(kHeaderSize, 0);

    // DOS Header ("MZ") + e_lfanew = 0x80
    image[0] = 'M';
    image[1] = 'Z';
    Write32(image, 0x3C, 0x80u);

    // PE Signature ("PE\0\0")
    image[0x80] = 'P';
    image[0x81] = 'E';

    // COFF File Header at 0x84
    const std::size_t coffOff = 0x84;
    const std::uint16_t optionalHeaderSize = is64 ? 240u : 224u;
    Write16(image, coffOff + 0, expectedMachine);
    Write16(image, coffOff + 2, static_cast<std::uint16_t>(peSections.size()));
    Write16(image, coffOff + 16, optionalHeaderSize); // SizeOfOptionalHeader
    // PE32+: EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE; PE32: EXECUTABLE_IMAGE | 32BIT_MACHINE.
    Write16(image, coffOff + 18, is64 ? 0x0022u : 0x0102u);

    // Optional Header at 0x98.
    const std::size_t optOff = coffOff + 20;
    if (is64)
    {
        Write16(image, optOff + 0, 0x020Bu); // PE32+
        Write32(image, optOff + 4, static_cast<std::uint32_t>(textBytes.size()));
        Write32(image, optOff + 16, textRva + entryIt->second.Offset); // AddressOfEntryPoint
        Write32(image, optOff + 20, textRva); // BaseOfCode
        Write64(image, optOff + 24, imageBase); // ImageBase
        Write32(image, optOff + 32, kSectionAlignment);
        Write32(image, optOff + 36, kFileAlignment);
        Write16(image, optOff + 40, 6u); // MajorOperatingSystemVersion
        Write16(image, optOff + 48, 6u); // MajorSubsystemVersion
        Write32(image, optOff + 56, sizeOfImage);
        Write32(image, optOff + 60, kHeaderSize);
        Write16(image, optOff + 68, request.Subsystem == Subsystem::Windows ? 2u : 3u);
        Write16(image, optOff + 70, 0x0100u); // NX_COMPAT
        Write64(image, optOff + 72, 0x100000ull); // SizeOfStackReserve
        Write64(image, optOff + 80, 0x1000ull);   // SizeOfStackCommit
        Write64(image, optOff + 88, 0x100000ull); // SizeOfHeapReserve
        Write64(image, optOff + 96, 0x1000ull);   // SizeOfHeapCommit
        Write32(image, optOff + 108, 16u);        // NumberOfRvaAndSizes

        if (idataRva != 0)
        {
            // DataDirectory[1] = Import Directory
            Write32(image, optOff + 112 + 1 * 8 + 0, idataRva);
            Write32(image, optOff + 112 + 1 * 8 + 4, static_cast<std::uint32_t>(idataBytes.size()));
            // DataDirectory[12] = IAT
            Write32(image, optOff + 112 + 12 * 8 + 0, idataRva + iatOffsetInIdata);
            Write32(image, optOff + 112 + 12 * 8 + 4, iatTotalSize);
        }
    }
    else
    {
        const std::uint32_t baseOfData = rdataRva != 0 ? rdataRva : (dataRva != 0 ? dataRva : textRva);
        Write16(image, optOff + 0, 0x010Bu); // PE32
        Write32(image, optOff + 4, static_cast<std::uint32_t>(textBytes.size())); // SizeOfCode
        Write32(image, optOff + 16, textRva + entryIt->second.Offset); // AddressOfEntryPoint
        Write32(image, optOff + 20, textRva); // BaseOfCode
        Write32(image, optOff + 24, baseOfData); // BaseOfData
        Write32(image, optOff + 28, static_cast<std::uint32_t>(imageBase)); // ImageBase
        Write32(image, optOff + 32, kSectionAlignment);
        Write32(image, optOff + 36, kFileAlignment);
        Write16(image, optOff + 40, 6u); // MajorOperatingSystemVersion
        Write16(image, optOff + 48, 6u); // MajorSubsystemVersion
        Write32(image, optOff + 56, sizeOfImage);
        Write32(image, optOff + 60, kHeaderSize);
        Write16(image, optOff + 68, request.Subsystem == Subsystem::Windows ? 2u : 3u);
        Write16(image, optOff + 70, 0x0100u); // NX_COMPAT
        Write32(image, optOff + 72, 0x100000u); // SizeOfStackReserve
        Write32(image, optOff + 76, 0x1000u);   // SizeOfStackCommit
        Write32(image, optOff + 80, 0x100000u); // SizeOfHeapReserve
        Write32(image, optOff + 84, 0x1000u);   // SizeOfHeapCommit
        Write32(image, optOff + 88, 0u);        // LoaderFlags
        Write32(image, optOff + 92, 16u);       // NumberOfRvaAndSizes

        if (idataRva != 0)
        {
            const std::size_t dataDirsOff = optOff + 96;
            // DataDirectory[1] = Import Directory
            Write32(image, dataDirsOff + 1 * 8 + 0, idataRva);
            Write32(image, dataDirsOff + 1 * 8 + 4, static_cast<std::uint32_t>(idataBytes.size()));
            // DataDirectory[12] = IAT
            Write32(image, dataDirsOff + 12 * 8 + 0, idataRva + iatOffsetInIdata);
            Write32(image, dataDirsOff + 12 * 8 + 4, iatTotalSize);
        }
    }

    // Section Headers at 0x98 + optionalHeaderSize (PE32+ 0x188, PE32 0x178).
    const std::size_t secHdrOff = optOff + optionalHeaderSize;
    for (std::size_t i = 0; i < peSections.size(); ++i)
    {
        const PeSectionInfo& sec = peSections[i];
        const std::size_t off = secHdrOff + i * 40;
        const std::size_t nameLen = std::min<std::size_t>(sec.Name.size(), 8);
        std::memcpy(image.data() + off, sec.Name.data(), nameLen);
        Write32(image, off + 8, sec.VirtualSize);
        Write32(image, off + 12, sec.Rva);
        Write32(image, off + 16, sec.RawSize);
        Write32(image, off + 20, sec.RawOffset);
        Write32(image, off + 36, sec.Characteristics);
    }

    for (const PeSectionInfo& sec : peSections)
    {
        if (sec.Bytes == nullptr || sec.Bytes->empty()) continue;
        image.resize(sec.RawOffset + sec.RawSize, 0);
        std::memcpy(image.data() + sec.RawOffset, sec.Bytes->data(), sec.Bytes->size());
    }

    std::ofstream out(request.Output, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        WriteLog(request.LogPath, "could not open output '" + request.Output.string() + "'.\n");
        return 1;
    }
    out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    if (!out)
    {
        WriteLog(request.LogPath, "could not write output '" + request.Output.string() + "'.\n");
        return 1;
    }

    return 0;
}

} // namespace Emux
