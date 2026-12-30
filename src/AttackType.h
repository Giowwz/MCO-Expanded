#pragma once
#include <string_view>

// The game decides power damage, stamina cost and perks from the player's current attack data, not from the
// animation. Attacks MCO Expanded starts itself have none, and a press during an attack can replace it.
// This gives each attack data of its own type and keeps that type until the attack's recovery.
namespace AttackType
{
    void Install();
    void OnAnimation(RE::PlayerCharacter& player, std::string_view tag);
    void OnJumpAttack(RE::PlayerCharacter& player, bool power);  // Jump attacks have no start event.
    void OnLoopRelease();  // MCO's loop charge lets go: its release attack begins.
    void OnPress(RE::PlayerCharacter& player, bool power);       // Log only.
}
