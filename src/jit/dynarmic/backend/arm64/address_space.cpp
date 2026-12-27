// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2022 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include <algorithm>
#include <cstdio>

#include <bit>
#include <utility>

#include "dynarmic/backend/perf_map.h"
#include "dynarmic/interface/profiling.h"
#include "dynarmic/backend/arm64/a64_address_space.h"
#include "dynarmic/backend/arm64/a64_jitstate.h"
#include "dynarmic/backend/arm64/abi.h"
#include "dynarmic/backend/arm64/devirtualize.h"
#include "dynarmic/backend/arm64/emit_arm64.h"
#include "dynarmic/backend/arm64/stack_layout.h"
#include "dynarmic/common/cast_util.h"
#include "dynarmic/common/fp/fpcr.h"
#include "dynarmic/common/llvm_disassemble.h"
#include "dynarmic/interface/exclusive_monitor.h"
#include "dynarmic/ir/location_descriptor.h"

#ifdef _WIN32
#    include <cstdlib>
#    include <cstring>
#else
#    include <sys/mman.h>
#    include <unistd.h>
#endif

namespace Dynarmic::Backend::Arm64 {

AddressSpace::FastDispatchTable::~FastDispatchTable() {
    if (!entries) {
        return;
    }
#ifdef _WIN32
    std::free(entries);
#else
    munmap(entries, count * sizeof(FastDispatchEntry));
#endif
}

void AddressSpace::FastDispatchTable::Allocate(std::size_t entry_count) {
    ASSERT(!entries && entry_count > 0);
    count = entry_count;
#ifdef _WIN32
    entries = static_cast<FastDispatchEntry*>(std::calloc(count, sizeof(FastDispatchEntry)));
    ASSERT(entries);
#else
    void* const pages = mmap(nullptr, count * sizeof(FastDispatchEntry), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT(pages != MAP_FAILED);
    entries = static_cast<FastDispatchEntry*>(pages);
#endif
}

void AddressSpace::FastDispatchTable::Clear() {
    if (!entries) {
        return;
    }
#ifdef _WIN32
    std::memset(entries, 0, count * sizeof(FastDispatchEntry));
#else
    // Private anonymous pages read as zero again after MADV_DONTNEED.
    if (madvise(entries, count * sizeof(FastDispatchEntry), MADV_DONTNEED) != 0) {
        std::fill_n(entries, count, FastDispatchEntry{0, nullptr});
    }
#endif
}

AddressSpace::AddressSpace(std::size_t code_cache_size)
    : ir_block{IR::LocationDescriptor{0}}
    , code_cache_size(code_cache_size)
    , mem(code_cache_size)
    , code(mem.ptr(), mem.ptr())
    , fastmem_manager(exception_handler)
{
    ASSERT(code_cache_size <= 128 * 1024 * 1024 && "code_cache_size > 128 MiB not currently supported");

    exception_handler.Register(mem, code_cache_size);
    exception_handler.SetFastmemCallback([this](u64 host_pc) {
        return FastmemCallback(host_pc);
    });
}

AddressSpace::~AddressSpace() {
    CountCache(-static_cast<s64>(counted_code), -static_cast<s64>(counted_records), 0);
}

void AddressSpace::CountTotals(std::uint64_t dropped) {
    const std::size_t written = static_cast<std::size_t>(code.offset());
    const std::size_t records = blocks.size() * sizeof(BlockRecord) + links.size() * sizeof(LinkRecord) + accesses.size() * sizeof(AccessRecord)
                              + targets.bucket_count() * (sizeof(decltype(targets)::value_type) + 1);
    CountCache(static_cast<s64>(written - counted_code), static_cast<s64>(records - counted_records), dropped);
    counted_code = written;
    counted_records = records;
}

CodePtr AddressSpace::Get(IR::LocationDescriptor descriptor) {
    const auto iter = targets.find(descriptor);
    return iter != targets.end() ? CodeAt(iter->second.entry) : nullptr;
}

std::size_t AddressSpace::FindBlock(std::size_t offset) const {
    const auto after = std::upper_bound(blocks.begin(), blocks.end(), offset, [](std::size_t at, const BlockRecord& block) { return at < block.entry; });
    return after == blocks.begin() ? blocks.size() : static_cast<std::size_t>(after - blocks.begin()) - 1;
}

std::optional<IR::LocationDescriptor> AddressSpace::ReverseGetLocation(CodePtr host_pc) {
    if (const auto index = FindBlock(host_pc - CodeAt(0)); index != blocks.size()) {
        return blocks[index].location;
    }
    return std::nullopt;
}

CodePtr AddressSpace::ReverseGetEntryPoint(CodePtr host_pc) {
    if (const auto index = FindBlock(host_pc - CodeAt(0)); index != blocks.size()) {
        return CodeAt(blocks[index].entry);
    }
    return nullptr;
}

CodePtr AddressSpace::GetOrEmit(IR::LocationDescriptor descriptor) {
    if (CodePtr block_entry = Get(descriptor)) {
        return block_entry;
    }
    CompileTimingScope timing{DescriptorPC(descriptor), IsA32(), descriptor.Value()};
    SetCompilePhase(CompilePhase::Decode);
    GenerateIR(ir_block, descriptor);
    SetCompilePhase(CompilePhase::Emit);
    const CodePtr entry_point = Emit(ir_block);
    SetCompilePhase(CompilePhase::Finalize);
    timing.Complete();
    return entry_point;
}

void AddressSpace::InvalidateBasicBlocks(const ::Common::unordered_set<IR::LocationDescriptor>& descriptors) {
    UnprotectCodeMemory();
    std::uint64_t dropped = 0;

    for (const auto& descriptor : descriptors) {
        const auto iter = targets.find(descriptor);
        if (iter == targets.end() || iter->second.entry == none) {
            continue;
        }

        // Unlink before removal because InvalidateBasicBlocks can be called within a fastmem callback,
        // and the currently executing block may have references to itself which need to be unlinked.
        Relink(iter->second, nullptr);

        if (!fast_dispatch_table.empty()) {
            FastDispatchEntry& entry = fast_dispatch_table[FastDispatchIndex(descriptor.Value())];
            if (entry.location == ~descriptor.Value()) {
                entry = {0, nullptr};
            }
        }

        // Its records stay: a block dropped within a fastmem callback runs on, to its next access.
        const std::size_t index = FindBlock(std::exchange(iter->second.entry, none));
        const bool last = index + 1 == blocks.size();
        for (std::size_t i = blocks[index].links; i < (last ? links.size() : blocks[index + 1].links); ++i) {
            links[i].dropped = true;
        }
        dropped_code += (last ? static_cast<std::size_t>(code.offset()) : blocks[index + 1].entry) - blocks[index].entry;
        ++dropped;
    }
    CountTotals(dropped);
    SyncPatchedCode();
    // Sites keep only a PC and code: any invalidation empties them all (x64).
    ResetDispatchSites();

    ProtectCodeMemory();
}

void AddressSpace::ResetDispatchSites() {
    // An empty slot's ~0 tag matches only a branch to PC ~0, which the miss
    // handler dispatches without caching.
    std::fill(dispatch_sites.begin(), dispatch_sites.end(),
              FastDispatchEntry{~u64{0}, static_cast<CodePtr>(prelude_info.dispatch_site_miss)});
}

void AddressSpace::ClearCache() {
    fast_dispatch_table.Clear();
    ResetDispatchSites();
    next_dispatch_site = 0;
    blocks.clear();
    links.clear();
    accesses.clear();
    targets.clear();
    dropped_code = 0;
    ClearBlockRanges();
#ifdef __linux__
    // The pages go back to the system until new code needs them.
    const std::size_t page = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    const std::size_t first = (static_cast<std::size_t>(prelude_info.end_of_prelude) + page - 1) & ~(page - 1);
    const std::size_t last = (static_cast<std::size_t>(code.offset()) + page - 1) & ~(page - 1);
    if (last > first) {
        madvise(reinterpret_cast<CodePtr>(mem.ptr()) + first, last - first, MADV_DONTNEED);
    }
#endif
    code.set_offset(prelude_info.end_of_prelude);
    CountTotals();
    // Venture: a clear inside Run (a compile that found the cache full) leaves
    // the return stack buffer, which lives on the run's stack, pointing into
    // code that is about to be overwritten; the dispatcher resets it (as x64
    // resets its RSB on every cache clear).
    rsb_reset_pending = 1;
    PerfMapClear();
}

void AddressSpace::ReclaimDroppedCode() {
    constexpr std::size_t worthwhile = 8 * 1024 * 1024;
    if (dropped_code > worthwhile && dropped_code > static_cast<std::size_t>(code.offset() - prelude_info.end_of_prelude) / 2) {
        ClearCache();
    }
}

void AddressSpace::EmitRSBResetAfterCompile(oaknut::Label& l_return_to_dispatcher) {
    using namespace oaknut::util;

    oaknut::Label done;
    code.MOV(Xscratch0, std::bit_cast<u64>(&rsb_reset_pending));
    code.LDRB(Wscratch1, Xscratch0);
    code.CBZ(Wscratch1, done);
    code.STRB(WZR, Xscratch0);
    code.LDR(Xscratch0, l_return_to_dispatcher);
    for (std::size_t i = 0; i < RSBEntries(!IsA32()); i++) {
        code.STR(Xscratch0, SP, offsetof(StackLayout, rsb) + offsetof(RSBEntry, code_ptr) + i * sizeof(RSBEntry));
    }
    code.l(done);
}

CodePtr AddressSpace::FastDispatchFill(IR::LocationDescriptor descriptor) {
    const CodePtr code_ptr = GetOrEmit(descriptor);
    // GetOrEmit may have cleared the cache; code_ptr is valid either way.
    fast_dispatch_table[FastDispatchIndex(descriptor.Value())] = {~descriptor.Value(), code_ptr};
    return code_ptr;
}

void AddressSpace::EmitFastDispatchProbe(oaknut::Label& l_return_to_dispatcher, bool reset_rsb, u64* census, oaknut::Label* found) {
    using namespace oaknut::util;

    oaknut::Label miss, l_this, l_fill, l_table;
    // FastDispatchIndex(X0) * sizeof(FastDispatchEntry)
    code.EOR(Xscratch0, X0, X0, LSR, 16);
    code.EOR(Xscratch0, Xscratch0, X0, LSR, 32);
    code.UBFX(Xscratch0, Xscratch0, 1, fast_dispatch_bits);
    code.LDR(Xscratch1, l_table);
    code.ADD(Xscratch1, Xscratch1, Xscratch0, LSL, 4);
    code.LDP(Xscratch0, Xscratch1, Xscratch1);
    // The tag is ~location: tag XNOR location is zero on a hit.
    code.EON(Xscratch0, Xscratch0, X0);
    code.CBNZ(Xscratch0, miss);
    if (found) {
        code.B(*found);
    } else {
        code.BR(Xscratch1);
    }

    code.l(miss);
    if (census) {
        code.MOV(Xscratch0, std::bit_cast<u64>(census + 3));
        code.LDR(Xscratch1, Xscratch0);
        code.ADD(Xscratch1, Xscratch1, 1);
        code.STR(Xscratch1, Xscratch0);
    }
    code.MOV(X1, X0);
    code.LDR(X0, l_this);
    code.LDR(Xscratch0, l_fill);
    code.BLR(Xscratch0);
    if (reset_rsb) {
        EmitRSBResetAfterCompile(l_return_to_dispatcher);
    }
    if (found) {
        code.MOV(Xscratch1, X0);
        code.B(*found);
    } else {
        code.BR(X0);
    }

    const auto fill = [](AddressSpace& self, u64 location) -> CodePtr {
        return self.FastDispatchFill(IR::LocationDescriptor{location});
    };
    code.align(8);
    code.l(l_this);
    code.dx(std::bit_cast<u64>(this));
    code.l(l_fill);
    code.dx(std::bit_cast<u64>(static_cast<CodePtr (*)(AddressSpace&, u64)>(fill)));
    code.l(l_table);
    code.dx(std::bit_cast<u64>(fast_dispatch_table.data()));
}

bool AddressSpace::Precompile(IR::LocationDescriptor descriptor, std::size_t min_space) {
    if (Get(descriptor)) {
        return true;
    }
    if (GetRemainingSize() < min_space) {
        return false;
    }
    GetOrEmit(descriptor);
    return true;
}

// A block's code runs to the next block's entry (its own thunks follow it).
void AddressSpace::ResolveHostAddresses(const std::uintptr_t* addresses, std::uint64_t* locations,
                                        std::size_t count) const {
    const auto first = reinterpret_cast<std::uintptr_t>(CodeBegin());
    for (std::size_t i = 0; i < count; ++i) {
        locations[i] = 0;
        if (addresses[i] < first || addresses[i] - first >= CodeSize()) {
            continue;
        }
        if (const auto index = FindBlock(addresses[i] - first); index != blocks.size()) {
            locations[i] = blocks[index].location.Value();
        }
    }
}

void AddressSpace::ReserveBlocks(std::size_t count) {
    targets.reserve(targets.size() + count);
}

std::size_t AddressSpace::GetRemainingSize() {
    return code_cache_size - static_cast<std::size_t>(code.offset());
}

CodePtr AddressSpace::Emit(IR::Block& block) {
    if (GetRemainingSize() < 1024 * 1024) {
        ClearCache();
    }
    if (!emit_config) {
        emit_config.emplace(GetEmitConfig());
    }

    UnprotectCodeMemory();

    EmitArm64(code, block, *emit_config, fastmem_manager, emitted);

    const CodePtr entry_point = emitted.entry_point;
    const u32 entry = static_cast<u32>(entry_point - CodeAt(0));
    {
        TargetRecord& target = targets[block.Location()];
        ASSERT(target.entry == none);
        target.entry = entry;
    }
    blocks.push_back({block.Location(), entry, static_cast<u32>(links.size()), static_cast<u32>(accesses.size())});
    for (const auto& [code_offset, patch] : emitted.fastmem_patch_info) {
        accesses.push_back({static_cast<u32>(entry + code_offset), static_cast<u32>(std::bit_cast<CodePtr>(patch.fc.call_pc) - CodeAt(0)),
                            std::get<1>(patch.marker), patch.recompile});
    }

    Link(emitted);
    Relink(targets.find(block.Location())->second, entry_point);

    patched_code.emplace_back(reinterpret_cast<std::uintptr_t>(entry_point), emitted.size);
    SyncPatchedCode();
    ProtectCodeMemory();

    RegisterNewBasicBlock(block, emitted);
    CountTotals();
    SetCompilePhase(CompilePhase::Registration);
    if (PerfMapActive())
        PerfMapRegister(entry_point, entry_point + emitted.size, FriendlyName(block.Location()));

    return entry_point;
}

// Venture: makes written code visible to instruction fetch, all of it with one
// pair of barriers. CTR_EL0 says which of the two steps this CPU needs.
void AddressSpace::SyncPatchedCode() {
#if defined(__aarch64__) && !defined(__APPLE__) && !defined(_WIN32)
    if (patched_code.empty()) {
        return;
    }
    std::uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const auto each_line = [&](std::size_t line, auto&& function) {
        for (const auto& [begin, size] : patched_code) {
            for (std::uintptr_t address = begin & ~(line - 1); address < begin + size; address += line) {
                function(address);
            }
        }
    };
    if (!(ctr & (1ull << 28))) {  // IDC: data cache cleaning is not required
        each_line(std::size_t{4} << ((ctr >> 16) & 15), [](std::uintptr_t address) {
            __asm__ volatile("dc cvau, %0" : : "r"(address) : "memory");
        });
    }
    __asm__ volatile("dsb ish" : : : "memory");
    if (!(ctr & (1ull << 29))) {  // DIC: instruction cache invalidation is not required
        each_line(std::size_t{4} << (ctr & 15), [](std::uintptr_t address) {
            __asm__ volatile("ic ivau, %0" : : "r"(address) : "memory");
        });
        __asm__ volatile("dsb ish" : : : "memory");
    }
    __asm__ volatile("isb" : : : "memory");
#else
    for (const auto& [begin, size] : patched_code) {
        mem.invalidate(reinterpret_cast<u32*>(begin), size);
    }
#endif
    patched_code.clear();
}

void AddressSpace::Link(const EmittedBlockInfo& block_info) {
    using namespace oaknut;
    using namespace oaknut::util;

    for (auto [ptr_offset, target] : block_info.relocations) {
        CodeGenerator c{mem.ptr(), mem.ptr()};
        c.set_xptr(reinterpret_cast<u32*>(block_info.entry_point + ptr_offset));

        switch (target) {
        case LinkTarget::ReturnToDispatcher:
            c.B(prelude_info.return_to_dispatcher);
            break;
        case LinkTarget::ReturnFromRunCode:
            c.B(prelude_info.return_from_run_code);
            break;
        case LinkTarget::FastDispatch:
            c.B(prelude_info.fast_dispatch);
            break;
        case LinkTarget::DispatchSiteMiss:
            c.B(prelude_info.dispatch_site_miss);
            break;
        // { this, vaddr, size }
        case LinkTarget::ReadMemory8:
            c.BL(prelude_info.read_memory_8);
            break;
        case LinkTarget::ReadMemory16:
            c.BL(prelude_info.read_memory_16);
            break;
        case LinkTarget::ReadMemory32:
            c.BL(prelude_info.read_memory_32);
            break;
        case LinkTarget::ReadMemory64:
            c.BL(prelude_info.read_memory_64);
            break;
        case LinkTarget::ReadMemory128:
            c.BL(prelude_info.read_memory_128);
            break;
        // { this, vaddr, size }
        case LinkTarget::WrappedReadMemory8:
            c.BL(prelude_info.wrapped_read_memory_8);
            break;
        case LinkTarget::WrappedReadMemory16:
            c.BL(prelude_info.wrapped_read_memory_16);
            break;
        case LinkTarget::WrappedReadMemory32:
            c.BL(prelude_info.wrapped_read_memory_32);
            break;
        case LinkTarget::WrappedReadMemory64:
            c.BL(prelude_info.wrapped_read_memory_64);
            break;
        case LinkTarget::WrappedReadMemory128:
            c.BL(prelude_info.wrapped_read_memory_128);
            break;
        //
        case LinkTarget::ExclusiveReadMemory8:
            c.BL(prelude_info.exclusive_read_memory_8);
            break;
        case LinkTarget::ExclusiveReadMemory16:
            c.BL(prelude_info.exclusive_read_memory_16);
            break;
        case LinkTarget::ExclusiveReadMemory32:
            c.BL(prelude_info.exclusive_read_memory_32);
            break;
        case LinkTarget::ExclusiveReadMemory64:
            c.BL(prelude_info.exclusive_read_memory_64);
            break;
        case LinkTarget::ExclusiveReadMemory128:
            c.BL(prelude_info.exclusive_read_memory_128);
            break;
        // { this, vaddr, value, size }
        case LinkTarget::WriteMemory8:
            c.BL(prelude_info.write_memory_8);
            break;
        case LinkTarget::WriteMemory16:
            c.BL(prelude_info.write_memory_16);
            break;
        case LinkTarget::WriteMemory32:
            c.BL(prelude_info.write_memory_32);
            break;
        case LinkTarget::WriteMemory64:
            c.BL(prelude_info.write_memory_64);
            break;
        case LinkTarget::WriteMemory128:
            c.BL(prelude_info.write_memory_128);
            break;
        //
        case LinkTarget::WrappedWriteMemory8:
            c.BL(prelude_info.wrapped_write_memory_8);
            break;
        case LinkTarget::WrappedWriteMemory16:
            c.BL(prelude_info.wrapped_write_memory_16);
            break;
        case LinkTarget::WrappedWriteMemory32:
            c.BL(prelude_info.wrapped_write_memory_32);
            break;
        case LinkTarget::WrappedWriteMemory64:
            c.BL(prelude_info.wrapped_write_memory_64);
            break;
        case LinkTarget::WrappedWriteMemory128:
            c.BL(prelude_info.wrapped_write_memory_128);
            break;
        //
        case LinkTarget::ExclusiveWriteMemory8:
            c.BL(prelude_info.exclusive_write_memory_8);
            break;
        case LinkTarget::ExclusiveWriteMemory16:
            c.BL(prelude_info.exclusive_write_memory_16);
            break;
        case LinkTarget::ExclusiveWriteMemory32:
            c.BL(prelude_info.exclusive_write_memory_32);
            break;
        case LinkTarget::ExclusiveWriteMemory64:
            c.BL(prelude_info.exclusive_write_memory_64);
            break;
        case LinkTarget::ExclusiveWriteMemory128:
            c.BL(prelude_info.exclusive_write_memory_128);
            break;
        case LinkTarget::AtomicMemory:
            c.BL(prelude_info.atomic_memory);
            break;
        case LinkTarget::WrappedAtomicMemory:
            c.BL(prelude_info.wrapped_atomic_memory);
            break;
        case LinkTarget::AtomicCompareAndSwap128:
            c.BL(prelude_info.atomic_compare_and_swap_128);
            break;
        case LinkTarget::InlineExclusiveWriteFallback8:
            c.BL(prelude_info.inline_exclusive_write_fallback_8);
            break;
        case LinkTarget::InlineExclusiveWriteFallback16:
            c.BL(prelude_info.inline_exclusive_write_fallback_16);
            break;
        case LinkTarget::InlineExclusiveWriteFallback32:
            c.BL(prelude_info.inline_exclusive_write_fallback_32);
            break;
        case LinkTarget::InlineExclusiveWriteFallback64:
            c.BL(prelude_info.inline_exclusive_write_fallback_64);
            break;
        case LinkTarget::InlineExclusiveWriteFallback128:
            c.BL(prelude_info.inline_exclusive_write_fallback_128);
            break;
        case LinkTarget::CallSVC:
            c.BL(prelude_info.call_svc);
            break;
        case LinkTarget::CallSVCFast:
            c.BL(prelude_info.call_svc_fast);
            break;
        case LinkTarget::CallSVCFastKnown:
            c.BL(prelude_info.call_svc_fast_known);
            break;
        case LinkTarget::ExceptionRaised:
            c.BL(prelude_info.exception_raised);
            break;
        case LinkTarget::InstructionSynchronizationBarrierRaised:
            c.BL(prelude_info.isb_raised);
            break;
        case LinkTarget::InstructionCacheOperationRaised:
            c.BL(prelude_info.ic_raised);
            break;
        case LinkTarget::DataCacheOperationRaised:
            c.BL(prelude_info.dc_raised);
            break;
        case LinkTarget::GetCNTPCT:
            c.BL(prelude_info.get_cntpct);
            break;
        case LinkTarget::AddTicks:
            c.BL(prelude_info.add_ticks);
            break;
        case LinkTarget::GetTicksRemaining:
            c.BL(prelude_info.get_ticks_remaining);
            break;
        default:
            UNREACHABLE();
        }
    }

    const u32 entry = static_cast<u32>(block_info.entry_point - CodeAt(0));
    for (const auto& relocation : block_info.block_relocations) {
        TargetRecord& target = targets[relocation.target];
        links.push_back({static_cast<u32>(entry + relocation.code_offset),
                         relocation.unlinked_offset ? static_cast<u32>(entry + relocation.unlinked_offset) : 0,
                         target.links, relocation.type});
        target.links = static_cast<u32>(links.size() - 1);
        PatchLink(links.back(), CodeAt(target.entry));
    }
}

void AddressSpace::PatchLink(const LinkRecord& link, CodePtr target_ptr) {
    using namespace oaknut;
    using namespace oaknut::util;

    CodeGenerator c{mem.ptr(), mem.ptr()};
    c.set_xptr(reinterpret_cast<u32*>(CodeAt(link.code)));

    switch (link.type) {
    case BlockRelocationType::Branch:
        if (target_ptr) {
            c.B((void*)target_ptr);
        } else if (link.unlinked) {
            c.B((void*)CodeAt(link.unlinked));
        } else {
            c.NOP();
        }
        break;
    case BlockRelocationType::MoveToScratch1:
        if (target_ptr) {
            c.ADRL(Xscratch1, (void*)target_ptr);
        } else {
            c.ADRL(Xscratch1, prelude_info.return_to_dispatcher);
        }
        break;
    default:
        UNREACHABLE();
    }
}

void AddressSpace::Relink(TargetRecord& target, CodePtr target_ptr) {
    for (u32* at = &target.links; *at != none;) {
        LinkRecord& link = links[*at];
        if (link.dropped) {
            *at = link.next;
            continue;
        }
        PatchLink(link, target_ptr);
        // Only the branch changed, not the rest of the block.
        patched_code.emplace_back(reinterpret_cast<std::uintptr_t>(CodeAt(link.code)), link.type == BlockRelocationType::Branch ? 4 : 8);
        at = &link.next;
    }
}

FakeCall AddressSpace::FastmemCallback(u64 host_pc) {
    const std::size_t offset = std::bit_cast<CodePtr>(host_pc) - CodeAt(0);
    if (const std::size_t index = FindBlock(offset); index != blocks.size()) {
        const std::size_t end = index + 1 == blocks.size() ? accesses.size() : blocks[index + 1].accesses;
        for (std::size_t i = blocks[index].accesses; i < end; ++i) {
            const AccessRecord& access = accesses[i];
            if (access.code != offset) {
                continue;
            }
            const FakeCall fc{.call_pc = std::bit_cast<u64>(CodeAt(access.fallback))};
            if (access.recompile && fastmem_manager.MarkDoNotFastmem({blocks[index].location, access.marker})) {
                InvalidateBasicBlocks({blocks[index].location});
            }
            return fc;
        }
    }

    fmt::print("dynarmic: Segfault happened within JITted code at host_pc = {:016x}\n"
        "Segfault wasn't at a fastmem patch location!\n", host_pc);
    UNREACHABLE();
}

}  // namespace Dynarmic::Backend::Arm64
