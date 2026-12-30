#pragma once
#include "BlockRecovery.h"
#include <array>
#include <utility>

// Which attack the player's animation shows, from MCO's own start events. Engine-independent.
enum class AttackKind { kNone, kNormal, kPower, kSprint, kSprintPower, kJump, kJumpPower, kWeaponArt };

constexpr AttackKind KindStartedBy(std::string_view tag)
{
    if (tag == "MCO_AttackInitiate") return AttackKind::kNormal;
    if (tag == "MCO_PowerAttackInitiate") return AttackKind::kPower;  // Charge releases too.
    if (tag == "MCO_SprintAttackInitiate") return AttackKind::kSprint;
    if (tag == "MCO_SprintPowerAttackInitiate") return AttackKind::kSprintPower;
    if (tag == "MCO_WeaponArtInitiate") return AttackKind::kWeaponArt;
    return AttackKind::kNone;
}

constexpr bool IsPower(AttackKind kind)
{
    return kind == AttackKind::kPower || kind == AttackKind::kSprintPower || kind == AttackKind::kJumpPower ||
        kind == AttackKind::kWeaponArt;
}
constexpr bool IsJump(AttackKind kind) { return kind == AttackKind::kJump || kind == AttackKind::kJumpPower; }

constexpr const char* KindName(AttackKind kind)
{
    switch (kind) {
    case AttackKind::kNormal: return "normal";
    case AttackKind::kPower: return "power";
    case AttackKind::kSprint: return "sprint";
    case AttackKind::kSprintPower: return "sprint-power";
    case AttackKind::kJump: return "jump";
    case AttackKind::kJumpPower: return "jump-power";
    case AttackKind::kWeaponArt: return "weapon-art";
    default: return "none";
    }
}

// Attack data to use, best first, when the game supplied none of the right type.
constexpr std::array<const char*, 2> DataNames(AttackKind kind, bool dualWield)
{
    switch (kind) {
    case AttackKind::kSprint: return { "attackStartSprint", "attackStart" };
    case AttackKind::kSprintPower: return { "attackPowerStart_Sprint", "attackPowerStartInPlace" };
    case AttackKind::kPower:
    case AttackKind::kJumpPower: return { dualWield ? "attackPowerStartDualWield" : "attackPowerStartInPlace", "attackPowerStartInPlace" };
    case AttackKind::kWeaponArt: return { "attackPowerStartDualWield", "attackPowerStartInPlace" };  // MCO's own, for any weapon.
    default: return { dualWield ? "attackStartDualWield" : "attackStart", "attackStart" };
    }
}

// A weapon art pressed while the last attack fades out (0.2 s) starts that attack's graph node again: the node announces its old attack
// and the weapon art in one frame, in either order. The weapon art is what plays, so the other start is not a real one.
struct WeaponArtStart
{
    static constexpr std::int64_t kLimit = 30;  // Milliseconds; a real attack out of a weapon art needs a window first.
    std::int64_t since = -1000;

    bool Stray(std::string_view tag, std::int64_t now)
    {
        const auto kind = KindStartedBy(tag);
        if (kind == AttackKind::kWeaponArt) since = now;
        return kind != AttackKind::kNone && kind != AttackKind::kWeaponArt && now - since <= kLimit;
    }
};

struct AttackGuard
{
    static constexpr std::int64_t kLimit = 10000;  // Milliseconds; an unseen end cannot linger.
    AttackKind kind = AttackKind::kNone;
    std::int64_t since = 0;
    bool charged = false, looping = false;  // MCO's loop charge: see LoopCharge.h.

    void Start(AttackKind next, std::int64_t now) { kind = next; since = now; charged = looping = false; }
    void LoopReleased(std::int64_t now) { if (std::exchange(looping, false)) since = now; }
    void OnAnimation(std::string_view tag, std::int64_t now)
    {
        if (const auto next = KindStartedBy(tag); next != AttackKind::kNone) Start(next, now);
        else if (tag == "MCO_ChargedAttack") charged = kind == AttackKind::kPower;
        else if (tag == "MCO_LoopEvent") { if (std::exchange(charged, false)) looping = true; }
        else if (looping && IsRecoveryEvent(tag)) return;  // The release attack is still to come.
        else if (kind != AttackKind::kNone && IsRecoveryEvent(tag) && now - since < kOldClipLimit) return;
        else if (IsRecoveryEvent(tag)) kind = AttackKind::kNone;
        // A jump attack's own start raises attackStop; its end comes from the jump owner instead.
        else if (!IsJump(kind) && (BlockRecovery::IsEnd(tag) || BlockRecovery::IsInterruption(tag))) kind = AttackKind::kNone;
        else if (tag == "staggerStart" || tag == "bleedOutStart") kind = AttackKind::kNone;
    }
    bool Protects(std::int64_t now) const { return kind != AttackKind::kNone && (looping || now - since <= kLimit); }
    bool Wrong(bool hasData, bool powerData) const { return !hasData || powerData != IsPower(kind); }
};
