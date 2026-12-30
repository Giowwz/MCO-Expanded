#pragma once
#include <cstdint>
#include <cstring>
#include <span>

namespace ConditionHookDiagnostics
{
    struct Branch
    {
        const char* type = "none_recognized";
        std::uintptr_t destination{};
        std::uintptr_t pointerSlot{};
        bool detected{};
        bool indirect{};
    };

    // Decode only common entry jumps. Never dereference or execute a destination.
    inline Branch Decode(std::uintptr_t address, std::span<const std::uint8_t> bytes)
    {
        if (bytes.size() >= 5 && bytes[0] == 0xE9) {
            std::int32_t displacement;
            std::memcpy(&displacement, bytes.data() + 1, sizeof(displacement));
            return { "E9_rel32", address + 5 + displacement, 0, true, false };
        }
        if (bytes.size() >= 6 && bytes[0] == 0xFF && bytes[1] == 0x25) {
            std::int32_t displacement;
            std::memcpy(&displacement, bytes.data() + 2, sizeof(displacement));
            return { "FF25_RIP_indirect", 0, address + 6 + displacement, true, true };
        }
        if (bytes.size() >= 2 && bytes[0] == 0xEB) {
            std::int8_t displacement;
            std::memcpy(&displacement, bytes.data() + 1, sizeof(displacement));
            return { "EB_rel8", address + 2 + displacement, 0, true, false };
        }
        if (bytes.size() >= 12 && bytes[0] == 0x48 && bytes[1] == 0xB8 && bytes[10] == 0xFF && bytes[11] == 0xE0) {
            std::uint64_t destination;
            std::memcpy(&destination, bytes.data() + 2, sizeof(destination));
            return { "mov_rax_imm64_jmp_rax", static_cast<std::uintptr_t>(destination), 0, true, false };
        }
        return {};
    }
}
