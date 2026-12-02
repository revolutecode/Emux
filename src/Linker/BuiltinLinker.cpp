#include "Emux/Linker/Linker.hpp"
#include "Emux/Linker/CoffReader.hpp"

#ifdef EMUX_HAS_EMBEDDED_RUNTIME_COFF_X64
#include "Emux/Generator/RuntimeObject.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>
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

constexpr std::uint64_t kImageBase = 0x140000000ull;
constexpr std::uint32_t kSectionAlignment = 0x1000u;
constexpr std::uint32_t kFileAlignment = 0x200u;
constexpr std::uint32_t kHeaderSize = 0x400u;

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

} // namespace

int BuiltinLinker::Link(const LinkRequest& request)
{
    if (request.Arch != Architecture::X86_64)
    {
        WriteLog(request.LogPath, "builtin linker currently supports x86_64 PE32+ only.\n");
        return 1;
    }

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
        if (obj.Machine != kCoffMachineAmd64)
        {
            WriteLog(request.LogPath, "COFF object '" + path.string() + "' is not x86_64.\n");
            return 1;
        }
        objects.push_back(std::move(obj));
        objectNames.push_back(path.filename().string());
    }

#ifdef EMUX_HAS_EMBEDDED_RUNTIME_COFF_X64
    if (request.IncludeNumericRuntime)
    {
        CoffObject rtObj;
        std::string err;
        if (!ParseCoffObject(std::span<const std::uint8_t>(NumericRuntimeCoffX64, NumericRuntimeCoffX64Size), rtObj, err))
        {
            WriteLog(request.LogPath, "embedded runtime COFF invalid: " + err + "\n");
            return 1;
        }
        objects.push_back(std::move(rtObj));
        objectNames.push_back("<embedded-runtime>");
    }
#endif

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
        std::string Symbol;
        std::uint32_t ThunkOffset = 0; // offset in .text
        std::uint32_t IatRva = 0;
    };
    std::vector<ImportEntry> imports;
    std::unordered_map<std::string, std::size_t> importIndexBySym;

    auto getOrCreateImport = [&](const std::string& symName, const std::string& dllName) -> std::size_t
    {
        auto it = importIndexBySym.find(symName);
        if (it != importIndexBySym.end()) return it->second;

        const std::size_t idx = imports.size();
        ImportEntry entry;
        entry.Dll = dllName;
        entry.Symbol = symName;
        entry.ThunkOffset = static_cast<std::uint32_t>(textBytes.size());
        // Emit 6-byte thunk: FF 25 <disp32> (jmp qword ptr [rip + disp32])
        textBytes.insert(textBytes.end(), { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 });
        imports.push_back(std::move(entry));
        importIndexBySym.emplace(symName, idx);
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
            const auto dit = exportToDll.find(baseName);
            if (dit != exportToDll.end())
            {
                const std::size_t impIdx = getOrCreateImport(baseName, dit->second);
                out = ResolvedTarget{ ResolvedTarget::Type::ImportSlot, Bucket::Text, 0, impIdx };
                return true;
            }
        }

        const auto dit = exportToDll.find(sym.Name);
        if (dit != exportToDll.end())
        {
            const std::size_t impIdx = getOrCreateImport(sym.Name, dit->second);
            out = ResolvedTarget{ ResolvedTarget::Type::ImportThunk, Bucket::Text, imports[impIdx].ThunkOffset, impIdx };
            return true;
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
        std::size_t totalSlots = 0;
        for (const auto& [dll, list] : dllGroups) totalSlots += list.size() + 1;

        const std::uint32_t iltOffset = idtSize;
        const std::uint32_t iltSize = static_cast<std::uint32_t>(totalSlots * 8);
        iatOffsetInIdata = iltOffset + iltSize;
        iatTotalSize = iltSize;

        idataBytes.resize(iatOffsetInIdata + iatTotalSize, 0);

        std::size_t dllIdx = 0;
        std::size_t slotCursor = 0;
        for (const auto& [dll, list] : dllGroups)
        {
            const std::uint32_t descOff = static_cast<std::uint32_t>(dllIdx * 20);
            const std::uint32_t dllIltRva = idataRva + iltOffset + static_cast<std::uint32_t>(slotCursor * 8);
            const std::uint32_t dllIatRva = idataRva + iatOffsetInIdata + static_cast<std::uint32_t>(slotCursor * 8);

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
                const std::uint32_t iltEntryOff = iltOffset + static_cast<std::uint32_t>((slotCursor + j) * 8);
                const std::uint32_t iatEntryOff = iatOffsetInIdata + static_cast<std::uint32_t>((slotCursor + j) * 8);
                Write64(idataBytes, iltEntryOff, hnRva);
                Write64(idataBytes, iatEntryOff, hnRva);
                imports[impIdx].IatRva = idataRva + iatEntryOff;
            }

            slotCursor += list.size() + 1;
            ++dllIdx;
        }

        // Patch 6-byte IAT jump thunks in .text: FF 25 <disp32>.
        for (const ImportEntry& imp : imports)
        {
            const std::uint32_t thunkRva = textRva + imp.ThunkOffset;
            const std::int32_t disp = static_cast<std::int32_t>(imp.IatRva - (thunkRva + 6u));
            Write32(textBytes, imp.ThunkOffset + 2u, static_cast<std::uint32_t>(disp));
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
        if (!buf || rel.Offset + 4 > buf->size()) continue;

        const std::uint32_t locRva = bucketRva(rel.Sec) + rel.Offset;
        std::uint64_t targetRva = 0;
        std::uint64_t targetVa = 0;

        switch (rel.Target.Kind)
        {
            case ResolvedTarget::Type::Section:
                targetRva = bucketRva(rel.Target.Sec) + rel.Target.Offset;
                targetVa = kImageBase + targetRva;
                break;
            case ResolvedTarget::Type::ImportThunk:
                targetRva = textRva + imports[rel.Target.ImportIndex].ThunkOffset;
                targetVa = kImageBase + targetRva;
                break;
            case ResolvedTarget::Type::ImportSlot:
                targetRva = imports[rel.Target.ImportIndex].IatRva;
                targetVa = kImageBase + targetRva;
                break;
            case ResolvedTarget::Type::Absolute:
                targetRva = rel.Target.Offset;
                targetVa = rel.Target.Offset;
                break;
        }

        switch (rel.Type)
        {
            case 0x0001: // IMAGE_REL_AMD64_ADDR64
                if (rel.Offset + 8 <= buf->size())
                {
                    Write64(*buf, rel.Offset, Read64(buf->data() + rel.Offset) + targetVa);
                }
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
    }

    // 8. Assemble final PE32+ image.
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
    Write16(image, coffOff + 0, kCoffMachineAmd64);
    Write16(image, coffOff + 2, static_cast<std::uint16_t>(peSections.size()));
    Write16(image, coffOff + 16, 240u); // SizeOfOptionalHeader
    Write16(image, coffOff + 18, 0x0022u); // EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE

    // Optional Header (PE32+) at 0x98
    const std::size_t optOff = coffOff + 20;
    Write16(image, optOff + 0, 0x020Bu); // PE32+
    Write32(image, optOff + 4, static_cast<std::uint32_t>(textBytes.size()));
    Write32(image, optOff + 16, textRva + entryIt->second.Offset); // AddressOfEntryPoint
    Write32(image, optOff + 20, textRva); // BaseOfCode
    Write64(image, optOff + 24, kImageBase);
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

    // Section Headers at 0x98 + 240 = 0x188
    const std::size_t secHdrOff = optOff + 240;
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
