// The symbol table of the running program, read where the system mapped it (Symbols.h).
#include "Symbols.h"
#include <bit>
#include <cstdint>
#include <cstring>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <memory>

namespace bg3se::macos {
namespace {

nlist_64 const* Entries = nullptr;
char const* Names = nullptr;
uint32_t EntryCount = 0;
uint32_t NamesSize = 0;
intptr_t Slide = 0;
// Entry numbers plus one, by the hash of the name; a table twice as large as it has to be.
std::unique_ptr<uint32_t[]> Table;
uint32_t TableMask = 0;
size_t Usable = 0;

uint32_t HashName(char const* s, size_t length)
{
    uint64_t h = 0xcbf29ce484222325ull ^ length;
    while (length >= 8) {
        uint64_t part;
        memcpy(&part, s, 8);
        h = (h ^ part) * 0x9ddfea08eb382d69ull;
        h ^= h >> 32;
        s += 8;
        length -= 8;
    }
    while (length--) h = (h ^ (uint8_t)*s++) * 0x100000001b3ull;
    return (uint32_t)(h ^ (h >> 29));
}

// The program is the image of type MH_EXECUTE: libraries put in at the start can come before it.
mach_header_64 const* Program()
{
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        auto header = (mach_header_64 const*)_dyld_get_image_header(i);
        if (header && header->magic == MH_MAGIC_64 && header->filetype == MH_EXECUTE) {
            Slide = _dyld_get_image_vmaddr_slide(i);
            return header;
        }
    }
    return nullptr;
}

bool Defined(nlist_64 const& entry)
{
    return !(entry.n_type & N_STAB) && (entry.n_type & N_TYPE) == N_SECT && entry.n_un.n_strx && entry.n_un.n_strx < NamesSize;
}

}

bool LoadSymbols()
{
    if (Entries) return Usable > 0;
    auto header = Program();
    if (!header) return false;
    symtab_command const* table = nullptr;
    segment_command_64 const* linkedit = nullptr;
    auto command = (load_command const*)(header + 1);
    for (uint32_t i = 0; i < header->ncmds; ++i, command = (load_command const*)((char const*)command + command->cmdsize)) {
        if (command->cmd == LC_SYMTAB) table = (symtab_command const*)command;
        if (command->cmd == LC_SEGMENT_64 && strcmp(((segment_command_64 const*)command)->segname, SEG_LINKEDIT) == 0)
            linkedit = (segment_command_64 const*)command;
    }
    if (!table || !linkedit || !table->nsyms) return false;
    auto base = (char const*)(linkedit->vmaddr + Slide - linkedit->fileoff);
    Entries = (nlist_64 const*)(base + table->symoff);
    Names = base + table->stroff;
    EntryCount = table->nsyms;
    NamesSize = table->strsize;

    auto size = std::bit_ceil(EntryCount * 2u);
    Table = std::make_unique<uint32_t[]>(size);
    TableMask = size - 1;
    for (uint32_t i = 0; i < EntryCount; ++i) {
        if (!Defined(Entries[i])) continue;
        auto name = Names + Entries[i].n_un.n_strx;
        auto slot = HashName(name, strlen(name)) & TableMask;
        while (Table[slot]) slot = (slot + 1) & TableMask;
        Table[slot] = i + 1;
        ++Usable;
    }
    return Usable > 0;
}

size_t SymbolCount() { return Usable; }

void* Symbol(std::string_view mangled)
{
    if (!Usable) return nullptr;
    for (auto slot = HashName(mangled.data(), mangled.size()) & TableMask; Table[slot]; slot = (slot + 1) & TableMask) {
        auto const& entry = Entries[Table[slot] - 1];
        auto name = Names + entry.n_un.n_strx;
        if (strncmp(name, mangled.data(), mangled.size()) == 0 && name[mangled.size()] == 0) return (void*)(entry.n_value + Slide);
    }
    return nullptr;
}

void EachSymbol(std::string_view prefix, void (*found)(std::string_view, void*, void*), void* context)
{
    for (uint32_t i = 0; i < EntryCount; ++i) {
        if (!Defined(Entries[i])) continue;
        auto name = Names + Entries[i].n_un.n_strx;
        if (strncmp(name, prefix.data(), prefix.size()) == 0) found(name, (void*)(Entries[i].n_value + Slide), context);
    }
}

}
