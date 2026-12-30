#pragma once
#include "BlockRecovery.h"

// Moving during a recovery ends the attack, bash or MCO dodge it belongs to.
// Engine-independent. Closed by whatever starts next, so moving never cuts a new action short.
struct MoveRecovery
{
    static constexpr std::int64_t kLimit = 5000;  // Milliseconds; an unseen exit cannot linger.
    static constexpr float kStickMinimum = 0.15f;

    bool open = false;
    std::int64_t since = 0;
    std::int64_t began = -kOldClipLimit;

    void OnAnimation(std::string_view tag, std::int64_t now)
    {
        if (BlockRecovery::IsStart(tag)) began = now;
        if (IsRecoveryEvent(tag)) {
            if (now - began >= kOldClipLimit) { open = true; since = now; }
        }
        else if (BlockRecovery::IsStart(tag) || BlockRecovery::IsEnd(tag) || tag == "blockStart") open = false;
    }
    bool Wanted(std::int64_t now) const { return open && now - since <= kLimit; }
    static bool StickMoved(float x, float y) { return x * x + y * y >= kStickMinimum * kStickMinimum; }
};
