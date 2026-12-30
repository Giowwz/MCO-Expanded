#pragma once

#include <span>

namespace BashPowerEligibility
{
    // A conservative projection of the loaded native PowerBash idle conditions.
    // Unknown conditions cannot prove eligibility; a mandatory failed perk can
    // prove rejection. Any OR group keeps the original native preparation path.
    struct Condition
    {
        bool isOr;
        bool requiredSubjectPerk;
        bool perkPresent;
        bool knownTrue{};
    };

    inline bool HasRejectedRequiredPerk(std::span<const Condition> conditions)
    {
        for (const auto& condition : conditions)
            if (condition.isOr) return false;
        for (const auto& condition : conditions)
            if (condition.requiredSubjectPerk && !condition.perkPresent) return true;
        return false;
    }

    inline bool ProvenEligible(std::span<const Condition> conditions, bool bypassMissingPerk = false)
    {
        bool hasRequirement = false;
        for (const auto& condition : conditions) {
            if (condition.isOr) return false;
            if (condition.requiredSubjectPerk) {
                if (!condition.perkPresent && !bypassMissingPerk) return false;
                hasRequirement = true;
            } else if (!condition.knownTrue) return false;
        }
        return hasRequirement; // Removed/empty requirements remain native-owned.
    }
}
