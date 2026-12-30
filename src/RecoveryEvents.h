#pragma once
#include <cstdint>
#include <string_view>

// Every name that means "the attack may now be cancelled": MCO's own and BFCO's two spellings.
inline bool IsRecoveryEvent(std::string_view tag)
{
    return tag == "MCO_Recovery" || tag == "BFCO_DIY_recovery" || tag == "BFCO_DIY_Recovery";
}

// MCO blends into a new attack for 0.2 s while the old clip still runs and raises its own events. A recovery event
// this soon after a start (milliseconds, with a few frames to spare) belongs to the old clip, not to the new attack.
constexpr std::int64_t kOldClipLimit = 250;
