#pragma once
#include "ChargeEvents.h"
#include <string_view>

// Three-level charge: decides when the plugin must send the key-release event.
// The behavior graph picks the level; stage 3 is selected by the graph itself.
// Judged by whether the key is held at each stage, so chained attacks (pressed
// and possibly released before the attack begins) work like the first one.
struct ChargeRelease
{
    bool held = false;
    bool sent = false;
    int stage = -1;  // -1: no charge window

    static bool IsEnd(std::string_view tag)
    {
        return tag == "attackStop" || tag == "MCO_EndAnimation" ||
            tag == "MCO_AttackInitiate" || tag == "MCO_PowerAttackInitiate" ||
            tag == "MCO_BashInitiate" || tag == "MCO_BashPowerInitiate";
    }
    static bool IsStage(std::string_view tag) { return ChargeStage(tag) >= 0; }

    // Both return true when the release event must be sent now.
    bool Key(bool down)
    {
        held = down;
        return Take();
    }
    bool OnAnimation(std::string_view tag)
    {
        if (IsEnd(tag)) { stage = -1; sent = false; return false; }
        const int reached = ChargeStage(tag);
        if (reached == 0) { stage = 0; sent = false; return false; }
        if (stage < 0 || reached < 0) return false;
        stage = reached;
        return Take();
    }

private:
    bool Take()
    {
        if (held || sent || (stage != 1 && stage != 2)) return false;
        return sent = true;
    }
};
