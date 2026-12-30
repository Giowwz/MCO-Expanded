#pragma once
#include "BlockRecovery.h"
#include <utility>

// MCO's loop charge: an attack with MCO_ChargedAttack repeats a loop clip until attackRelease arrives.
// OCPA sends that event for the normal attack key only, so the plugin sends it for the power key.
// The loop's and release attack's own start events do not reach the plugin under their names, so the
// start is taken from MCO_LoopEvent and the end from the keys. Engine-independent.
struct LoopCharge
{
    bool power = false, normal = false;  // Keys held.
    bool charged = false;                // This attack announced a loop.
    bool looping = false;
    bool released = false;               // Until this attack ends or another begins.

    // MCO blends into the loop for MCO_BlendLength (0.2 s) and ignores the release meanwhile, so it is repeated.
    static constexpr int kResendStep = 50, kResendLimit = 600;  // Milliseconds.

    // Both return true when the loop must be released now.
    bool Key(bool isPower, bool down)
    {
        (isPower ? power : normal) = down;
        // The normal key releases even while power is held, as OCPA does.
        return !down && (!isPower || !normal) && Release();
    }
    bool OnAnimation(std::string_view tag)
    {
        if (tag == "MCO_ChargedAttack") charged = true;
        else if (tag == "MCO_LoopEvent" && charged) {
            charged = false;
            looping = true;
            return !power && !normal && Release();  // Let go before the loop began.
        }
        else if (BlockRecovery::IsBegin(tag) || BlockRecovery::IsEnd(tag) || tag == "blockStart" ||
            (BlockRecovery::IsInterruption(tag) && tag != "blockStop")) charged = looping = released = false;
        return false;
    }

private:
    bool Release() { return std::exchange(looping, false) && (released = true); }
};
