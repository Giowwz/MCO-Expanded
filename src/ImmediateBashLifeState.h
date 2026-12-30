#pragma once
#include "RE/Skyrim.h"

namespace ImmediateBashLifeState
{
    // Only the immediate-power-bash death guard. Other action gates remain in charge.
    constexpr bool Reject(RE::ACTOR_LIFE_STATE state) noexcept
    {
        return state == RE::ACTOR_LIFE_STATE::kDying || state == RE::ACTOR_LIFE_STATE::kDead;
    }

    constexpr const char* Name(RE::ACTOR_LIFE_STATE state) noexcept
    {
        switch (state) {
        case RE::ACTOR_LIFE_STATE::kAlive: return "Alive";
        case RE::ACTOR_LIFE_STATE::kDying: return "Dying";
        case RE::ACTOR_LIFE_STATE::kDead: return "Dead";
        case RE::ACTOR_LIFE_STATE::kUnconcious: return "Unconscious";
        case RE::ACTOR_LIFE_STATE::kReanimate: return "Reanimate";
        case RE::ACTOR_LIFE_STATE::kRecycle: return "Recycle";
        case RE::ACTOR_LIFE_STATE::kRestrained: return "Restrained";
        case RE::ACTOR_LIFE_STATE::kEssentialDown: return "EssentialDown";
        case RE::ACTOR_LIFE_STATE::kBleedout: return "Bleedout";
        default: return "Unknown";
        }
    }
}
