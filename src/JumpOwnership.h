#pragma once
#include <string_view>
namespace JumpOwnership
{
    bool IsActive(const RE::Actor& actor);
    void OnAnimation(const RE::Actor& actor, std::string_view tag);
    bool TakeNormalHold(const RE::Actor& actor, bool enabled, bool held, bool eligible);
    void CancelNormalHold(const RE::Actor& actor);
    void Install();
    void Reset();
}
