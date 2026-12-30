#pragma once
#include "AttackKeyRules.h"

// Our own power attack and weapon art keys. They ask the game for the same attacks a held attack button does,
// so stamina, perks and direction stay the game's. Off while One Click Power Attack is loaded.
namespace AttackKeys
{
    // Starts a power bash at once; false when it cannot vouch for it.
    using ImmediateBash = bool (*)(std::uint32_t key, int modifier);
    bool OtherModLoaded();
    void Install(ImmediateBash bash);
    bool Active();
    void Press(RE::PlayerCharacter& player, Kind kind);
    // Block, dodge or anything else that is not one of our attacks: a weapon art still waiting is dropped.
    void OtherPress();
    void OnAnimation(std::string_view tag);
    bool Attacking(RE::PlayerCharacter& player);

    // Which of our attacks this press is because a second key is held. The same answer until the button is let go,
    // and for every listener: such a press is not a normal attack or a block.
    Kind Combo(const RE::ButtonEvent& event);
    bool Claimed(std::uint32_t key);
    bool IsPowerKey(const RE::ButtonEvent& event);
    bool IsAttackButton(std::uint32_t key);
    bool Held(std::uint32_t key);
}
