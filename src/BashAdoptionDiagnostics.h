#pragma once
#include "BashPowerEligibility.h"
#include <string_view>

namespace BashAdoptionDiagnostics
{
    struct Trace
    {
        const char* reason = "accepted";
        int blocking = -1, held = -1, airborne = -1;
        unsigned conditions{}, required{}, heldPerks{}, playerID{}, alternatives{}, unknown{};
        int firstUnknownFunction = -1;
        const char* firstUnknownDetail = "none";
    };

    // Return the original predicate verbatim; recording never drives gameplay.
    inline bool Check(bool passed, const char* reason, Trace* trace)
    {
        if (trace) {
            if (std::string_view(reason) == "not_blocking") trace->blocking = passed;
            if (!passed) trace->reason = reason;
        }
        return passed;
    }

    // Explain already-evaluated local facts. Never evaluate native conditions again.
    inline const char* EligibilityReason(std::span<const BashPowerEligibility::Condition> conditions, bool bypassMissingPerk = false)
    {
        bool required = false;
        for (const auto& condition : conditions) {
            if (condition.isOr) return "eligibility_or_alternative";
            if (condition.requiredSubjectPerk) {
                if (!condition.perkPresent && !bypassMissingPerk) return "mandatory_perk_missing";
                required = true;
            } else if (!condition.knownTrue) return "eligibility_unrecognized_condition";
        }
        return required ? "accepted" : "mandatory_perk_not_found";
    }
}
