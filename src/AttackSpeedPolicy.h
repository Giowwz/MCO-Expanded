#pragma once
#include <cctype>
#include <cmath>
#include <string_view>

// Optional vanilla weapon speed for MCO attack clips. Engine-independent rules.
// Adapted from chenans1/MCO-weaponspeedmult-fix (MIT, Copyright (c) 2025 chenans1);
// licence text: package/Data/SKSE/Plugins/MCOExpanded-ThirdPartyNotices.txt.
namespace AttackSpeedPolicy
{
    inline bool StartsWith(std::string_view text, std::string_view lowercase)
    {
        if (text.size() < lowercase.size()) return false;
        for (std::size_t i = 0; i < lowercase.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(text[i])) != lowercase[i]) return false;
        return true;
    }

    // "Animations\MCO_attack1.hkx": any MCO clip except dodges.
    inline bool IsAttackClip(std::string_view path)
    {
        const auto separator = path.find_last_of("\\/");
        const auto file = separator == std::string_view::npos ? path : path.substr(separator + 1);
        return StartsWith(file, "mco_") && !StartsWith(file, "mco_dodge");
    }

    // The engine treats 0 as "no change"; anything unusable must not stop an attack.
    inline float Usable(float speed) { return std::isfinite(speed) && speed > 0.0f ? speed : 1.0f; }

    // One MCO clip swings both weapons, so dual wielding uses their average.
    inline float Multiplier(float right, float left, bool dualWield)
    {
        return dualWield ? 0.5f * (Usable(right) + Usable(left)) : Usable(right);
    }
}
