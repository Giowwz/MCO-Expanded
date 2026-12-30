#pragma once
#include "ChargeEvents.h"
#include <cstdint>
#include <string_view>

// Accessed on the game task thread only. A window permits at most one continuation.
struct NormalHoldState
{
    bool normal = false;
    bool window = false;
    bool sent = false;
    static bool IsBegin(std::string_view tag) { return tag == "MCO_AttackInitiate"; }
    static bool IsEnd(std::string_view tag)
    {
        return tag == "attackStop" || tag == "MCO_EndAnimation" ||
            tag == "MCO_PowerAttackInitiate" || tag == "MCO_BashInitiate" || tag == "MCO_BashPowerInitiate" ||
            tag == "MCO_SprintAttackInitiate" || tag == "MCO_SprintPowerAttackInitiate" ||
            ChargeStage(tag) == 0 || tag == "MCO_WeaponArtInitiate" || tag == "JumpUp";
    }
    void OnAnimation(std::string_view tag)
    {
        if (IsEnd(tag)) End();
        else if (IsBegin(tag)) Begin();
        else if (tag == "MCO_WinClose") window = false;
        else if (tag == "MCO_WinOpen") window = true;
    }
    void Begin() { normal = true; window = sent = false; }
    void End() { normal = window = sent = false; }
    bool Take(bool enabled, bool held, bool eligible)
    {
        if (!enabled || !held || !eligible || !normal || !window || sent) return false;
        sent = true;
        return true;
    }
};
