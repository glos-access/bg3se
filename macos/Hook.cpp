#include "Hook.h"
#include <cstring>
#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mutex>
#include <sys/mman.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace bg3se::macos {
namespace {

constexpr size_t PatchWords = 3; // ADRP, ADD, BR: reaches 4 GB either way
constexpr uint32_t NopOp = 0xd503201f;

std::mutex Lock;
std::string Error;

struct Installed { uint32_t Original[PatchWords]; };
std::unordered_map<void*, Installed> Hooks;

bool Refuse(std::string why) { Error = std::move(why); return false; }

int64_t SignExtend(uint64_t value, unsigned bits)
{
    auto shift = 64 - bits;
    return (int64_t)(value << shift) >> shift;
}

// Executable memory within 4 GB of the target, filled from one block per neighbourhood.
struct Island { uint8_t* Base; size_t Used; };
std::vector<Island> Islands;
constexpr size_t IslandSize = 0x10000;

bool Near(uintptr_t a, uintptr_t b)
{
    auto distance = a > b ? a - b : b - a;
    return distance < 0xf0000000ull;
}

uint8_t* Reserve(uintptr_t target, size_t size)
{
    for (auto& island : Islands)
        if (Near((uintptr_t)island.Base, target) && island.Used + size <= IslandSize) {
            auto at = island.Base + island.Used;
            island.Used += size;
            return at;
        }
    // Looked for upwards and downwards from the target; the kernel keeps to a free hint address.
    for (int64_t step = 0x10000000; step < 0xe0000000ll; step += 0x4000000) {
        for (auto hint : { target + step, target - step }) {
            hint &= ~(uintptr_t)(IslandSize - 1);
            auto page = mmap((void*)hint, IslandSize, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
            if (page == MAP_FAILED) continue;
            if (Near((uintptr_t)page, target)) {
                if (mprotect(page, IslandSize, PROT_READ | PROT_EXEC) != 0) { munmap(page, IslandSize); return nullptr; }
                Islands.push_back({ (uint8_t*)page, size });
                return (uint8_t*)page;
            }
            munmap(page, IslandSize);
        }
    }
    return nullptr;
}

void Jump(std::vector<uint32_t>& out, uint64_t to, unsigned reg)
{
    out.push_back(0x58000040 | reg);        // LDR Xreg, #8
    out.push_back(0xd61f0000 | (reg << 5)); // BR Xreg
    out.push_back((uint32_t)to);
    out.push_back((uint32_t)(to >> 32));
}

void LoadConstant(std::vector<uint32_t>& out, uint64_t value, unsigned reg)
{
    for (unsigned part = 0; part < 4; ++part)
        out.push_back((part ? 0xf2800000 : 0xd2800000) | (part << 21) | ((uint32_t)((value >> (part * 16)) & 0xffff) << 5) | reg);
}

// One instruction moved from "from" to the end of "out"; what it computes from its own address is
// replaced by the value it had.
bool Move(std::vector<uint32_t>& out, uint32_t op, uint64_t from, unsigned scratch)
{
    if ((op & 0x9f000000) == 0x90000000 || (op & 0x9f000000) == 0x10000000) { // ADRP, ADR
        auto imm = SignExtend((((op >> 5) & 0x7ffff) << 2) | ((op >> 29) & 3), 21);
        auto value = (op & 0x80000000) ? (from & ~0xfffull) + (uint64_t)(imm << 12) : from + (uint64_t)imm;
        LoadConstant(out, value, op & 31);
        return true;
    }
    if ((op & 0x7c000000) == 0x14000000) { // B, BL
        auto to = from + (uint64_t)(SignExtend(op & 0x3ffffff, 26) * 4);
        if (op & 0x80000000) {
            LoadConstant(out, to, scratch);
            out.push_back(0xd63f0000 | (scratch << 5)); // BLR
        } else Jump(out, to, scratch);
        return true;
    }
    bool conditional = (op & 0xff000010) == 0x54000000;  // B.cond
    bool compare = (op & 0x7e000000) == 0x34000000;      // CBZ, CBNZ
    bool test = (op & 0x7e000000) == 0x36000000;         // TBZ, TBNZ
    if (conditional || compare || test) {
        auto to = from + (uint64_t)((test ? SignExtend((op >> 5) & 0x3fff, 14) : SignExtend((op >> 5) & 0x7ffff, 19)) * 4);
        uint32_t two = 2u << 5;                          // taken: over the next instruction
        out.push_back((op & ~(test ? 0x7ffe0u : 0xffffe0u)) | two);
        out.push_back(0x14000005);                       // not taken: over the jump
        Jump(out, to, scratch);
        return true;
    }
    if ((op & 0x3b000000) == 0x18000000) return Refuse("a load relative to the instruction");
    if ((op & 0xfffffc1f) == 0xd65f0000 || (op & 0xfffffc1f) == 0xd61f0000) return Refuse("the function ends within the patch");
    out.push_back(op);
    return true;
}

// Registers 16 and 17 are the linker's scratch registers; code may still use them for itself.
bool Mentions(uint32_t op, unsigned reg)
{
    return (op & 31) == reg || ((op >> 5) & 31) == reg || ((op >> 16) & 31) == reg || ((op >> 10) & 31) == reg;
}

bool WritePage(void* target, void const* bytes, size_t size)
{
    auto pageSize = (uintptr_t)getpagesize();
    auto start = (uintptr_t)target & ~(pageSize - 1);
    auto end = ((uintptr_t)target + size + pageSize - 1) & ~(pageSize - 1);
    auto length = end - start;
    auto copy = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (copy == MAP_FAILED) return Refuse("no memory for the patched page");
    memcpy(copy, (void*)start, length);
    memcpy((uint8_t*)copy + ((uintptr_t)target - start), bytes, size);
    if (mprotect(copy, length, PROT_READ | PROT_EXEC) != 0) { munmap(copy, length); return Refuse("the patched page cannot be made executable"); }
    mach_vm_address_t at = start;
    vm_prot_t current{}, maximum{};
    auto result = mach_vm_remap(mach_task_self(), &at, length, 0, VM_FLAGS_FIXED | VM_FLAGS_OVERWRITE,
        mach_task_self(), (mach_vm_address_t)copy, false, &current, &maximum, VM_INHERIT_COPY);
    munmap(copy, length);
    if (result != KERN_SUCCESS) return Refuse(std::string("the page cannot be replaced: ") + mach_error_string(result));
    sys_icache_invalidate(target, size);
    return memcmp(target, bytes, size) == 0 || Refuse("the page kept its old content");
}

}

std::string const& HookError() { return Error; }

bool PatchCode(void* target, void const* bytes, size_t size)
{
    std::lock_guard _(Lock);
    return WritePage(target, bytes, size);
}

bool AttachHook(void* target, void* replacement, void** original)
{
    std::lock_guard _(Lock);
    if (!target || ((uintptr_t)target & 3)) return Refuse("no function at this address");
    if (Hooks.contains(target)) return Refuse("already hooked");
    Installed saved;
    memcpy(saved.Original, target, sizeof(saved.Original));

    bool uses16 = false, uses17 = false;
    for (auto op : saved.Original) { uses16 |= Mentions(op, 16); uses17 |= Mentions(op, 17); }
    if (uses16 && uses17) return Refuse("both scratch registers are in use");
    unsigned scratch = uses17 ? 16 : 17;

    std::vector<uint32_t> old;
    for (size_t i = 0; i < PatchWords; ++i)
        if (!Move(old, saved.Original[i], (uint64_t)target + i * 4, scratch)) return false;
    Jump(old, (uint64_t)target + PatchWords * 4, scratch);

    std::vector<uint32_t> code;
    Jump(code, (uint64_t)replacement, 17);
    auto entryWords = code.size();
    code.insert(code.end(), old.begin(), old.end());
    while (code.size() & 3) code.push_back(NopOp);

    auto island = Reserve((uintptr_t)target, code.size() * 4);
    if (!island) return Refuse("no memory near the function");
    if (!WritePage(island, code.data(), code.size() * 4)) return false;

    auto distance = (int64_t)(((uint64_t)island & ~0xfffull) - ((uint64_t)target & ~0xfffull)) >> 12;
    auto low = (uint32_t)((uint64_t)island & 0xfff);
    uint32_t patch[PatchWords] = {
        0x90000000u | (uint32_t)((distance & 3) << 29) | (uint32_t)(((distance >> 2) & 0x7ffff) << 5) | 17, // ADRP X17
        0x91000000u | (low << 10) | (17 << 5) | 17,                                                          // ADD X17
        0xd61f0000u | (17 << 5),                                                                              // BR X17
    };
    // Before the switch: the hook can run the moment the page is in place.
    if (original) *original = island + entryWords * 4;
    if (!WritePage(target, patch, sizeof(patch))) { if (original) *original = nullptr; return false; }
    Hooks.emplace(target, saved);
    return true;
}

bool DetachHook(void* target)
{
    std::lock_guard _(Lock);
    auto hook = Hooks.find(target);
    if (hook == Hooks.end()) return Refuse("not hooked");
    if (!WritePage(target, hook->second.Original, sizeof(hook->second.Original))) return false;
    Hooks.erase(hook);
    return true;
}

}
