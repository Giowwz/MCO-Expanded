#pragma once
#include "ChargeEvents.h"
#include <array>
#include <cstdint>
#include <string_view>

// Three-level charge for NPCs: which level an NPC goes for. Engine-independent.
namespace NPCChargeLevel
{
    // Chances for levels 1, 2 and 3. Levels missing from the clip are left out.
    inline constexpr std::array<std::uint32_t, 3> kWeights{ 50, 30, 20 };

    // Bit 0 = level 1, bit 1 = level 2, bit 2 = level 3; 0 for any other annotation.
    constexpr std::uint32_t StageBit(std::string_view annotation)
    {
        const int stage = ChargeStage(annotation);
        return stage > 0 ? 1u << (stage - 1) : 0u;
    }

    constexpr std::uint32_t TotalWeight(std::uint32_t levels)
    {
        std::uint32_t total = 0;
        for (std::uint32_t i = 0; i < kWeights.size(); ++i)
            if (levels & (1u << i)) total += kWeights[i];
        return total;
    }

    // Never returns a level the clip lacks: the NPC would wait for a release that never comes.
    constexpr int Pick(std::uint32_t levels, std::uint32_t roll)
    {
        const auto total = TotalWeight(levels);
        if (!total) return 1;
        roll %= total;
        for (std::uint32_t i = 0; i < kWeights.size(); ++i) {
            if (!(levels & (1u << i))) continue;
            if (roll < kWeights[i]) return static_cast<int>(i) + 1;
            roll -= kWeights[i];
        }
        return 1;
    }
}
