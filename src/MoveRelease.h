#pragma once
#include "BlockRecovery.h"

namespace RE { class PlayerCharacter; }

// Moving during a recovery ends the attack, but MCO keeps bAllowRotation on while the old clip fades out (0.2 s). The game reads that
// as "the animation moves the character": the movement keys do nothing and the clip's leftover movement plays at full strength.
// For that fade only, the game's own movement takes over at once. The graph, its variables and the fade itself stay as they are.
// Engine-independent.
struct MoveRelease
{
    static constexpr std::int64_t kLimit = 300;  // Milliseconds: the fade (200) and a few frames.

    bool active = false;
    std::int64_t since = 0;

    void Begin(std::int64_t now) { active = true; since = now; }
    // A new action moves the character by its own animation. attackStop is not one: the ended attack still sends it.
    void OnAnimation(std::string_view tag)
    {
        if (BlockRecovery::IsStart(tag) || BlockRecovery::IsInterruption(tag) || tag == "blockStart") active = false;
    }
    // Asked each frame with bAllowRotation. Once that is off, the fade is over and a later action may use it again.
    bool Overrides(bool allowRotation, std::int64_t now)
    {
        if (active && (!allowRotation || now - since > kLimit)) active = false;
        return active;
    }
};

namespace MoveReleaseHook
{
    void Install();
    void Begin(const RE::PlayerCharacter& player);  // The recovery was just ended by moving.
    void OnAnimation(std::string_view tag);
}
