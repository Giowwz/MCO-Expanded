#pragma once
#include "RecoveryEvents.h"
#include <cstdint>
#include <string_view>

// Holding block during an attack: raise it at the recovery event, or when the attack ends.
// The game ignores a block press made while attacking, so the plugin must resubmit it.
// Engine-independent; one submission per attack.
struct BlockRecovery
{
    enum class Phase { kIdle, kAttack, kRecovery, kEnded };
    enum class Action { kNone, kCancelRecovery, kRaise };
    static constexpr std::int64_t kRecoveryLimit = 5000;  // Milliseconds; an unseen exit cannot linger.
    static constexpr std::int64_t kEndedLimit = 500;

    Phase phase = Phase::kIdle;
    std::int64_t since = 0;
    std::int64_t began = -kOldClipLimit;  // The last attack, bash, dodge...

    static bool IsBegin(std::string_view tag)
    {
        return tag == "MCO_AttackInitiate" || tag == "MCO_PowerAttackInitiate" ||
            tag == "MCO_SprintAttackInitiate" || tag == "MCO_SprintPowerAttackInitiate" ||
            tag == "MCO_WeaponArtInitiate";
    }
    static bool IsEnd(std::string_view tag) { return tag == "attackStop" || tag == "MCO_EndAnimation"; }
    // Something else took over: the player's block then belongs to the game or to that mod.
    static bool IsInterruption(std::string_view tag)
    {
        return tag == "staggerStart" || tag == "recoilStart" || tag == "recoilLargeStart" ||
            tag == "bleedOutStart" || tag == "JumpUp" || tag == "blockStop" ||
            tag == "MCO_BashInitiate" || tag == "MCO_BashPowerInitiate" ||
            tag == "MCO_DodgeInitiate" || tag == "TKDodgeStart" || tag == "TKDR_DodgeStart";
    }

    // Something the old clip can still be fading under. Lowering a block is not.
    static bool IsStart(std::string_view tag) { return IsBegin(tag) || (IsInterruption(tag) && tag != "blockStop"); }

    void OnAnimation(std::string_view tag, std::int64_t now)
    {
        if (IsStart(tag)) began = now;
        if (IsInterruption(tag)) Set(Phase::kIdle, now);
        else if (IsBegin(tag)) Set(Phase::kAttack, now);
        else if (IsRecoveryEvent(tag)) {
            if (now - began >= kOldClipLimit) Set(Phase::kRecovery, now);  // Jump attacks have no begin event.
        }
        else if (IsEnd(tag) && (phase == Phase::kAttack || phase == Phase::kRecovery)) Set(Phase::kEnded, now);
    }

    // What a held block key asks for now. Does not change the state.
    Action Wanted(std::int64_t now) const
    {
        if (phase == Phase::kRecovery && now - since <= kRecoveryLimit) return Action::kCancelRecovery;
        if (phase == Phase::kEnded && now - since <= kEndedLimit) return Action::kRaise;
        return Action::kNone;
    }
    void Done() { phase = Phase::kIdle; }

    // Hand types from the behavior graph: 0 empty, 1-4 one-handed, 5-6 two-handed, 10 shield, 11 torch.
    // MCO's plugin lets the player block with two one-handed weapons (DW_Block) and with fists (H2H_Block).
    // Spells use the same key for the left hand, so they are left alone.
    static bool CanBlockWith(int right, int left)
    {
        if (left == 10) return right >= 0 && right <= 4;
        if (right == 5 || right == 6) return left == 0 || left == right;
        if (right == 0) return left == 0;
        return right >= 1 && right <= 4 && ((left >= 0 && left <= 4) || left == 11);
    }

private:
    void Set(Phase next, std::int64_t now) { phase = next; since = now; }
};
