#include "PCH.h"
#include "AttackSpeed.h"
#include "AttackSpeedPolicy.h"
#include "Settings.h"
#include <Windows.h>

namespace
{
    using UpdateFn = void (*)(RE::hkbClipGenerator*, const RE::hkbContext&, float);
    UpdateFn original{};
    bool stoodDown = false;

    bool DualWielding(const RE::Actor& actor)
    {
        const auto oneHanded = [&](bool left) {
            const auto* form = actor.GetEquippedObject(left);
            const auto* weapon = form ? form->As<RE::TESObjectWEAP>() : nullptr;
            if (!weapon) return false;
            const auto type = weapon->GetWeaponType();
            return type >= RE::WEAPON_TYPE::kOneHandSword && type <= RE::WEAPON_TYPE::kOneHandMace;
        };
        return oneHanded(false) && oneHanded(true);
    }

    // Third-person humanoid whose graph is updating, or null.
    RE::Actor* Attacker(const RE::hkbContext& context)
    {
        if (!context.character) return nullptr;
        const auto* graph = reinterpret_cast<const RE::BShkbAnimationGraph*>(
            reinterpret_cast<const std::byte*>(context.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
        const auto* raw = graph->projectName.c_str();
        const std::string_view project = raw ? raw : "";
        if (project.find("DefaultMale") == project.npos && project.find("DefaultFemale") == project.npos) return nullptr;
        return project.find("FirstPerson") == project.npos ? graph->holder : nullptr;
    }

    void Update(RE::hkbClipGenerator* clip, const RE::hkbContext& context, float timestep)
    {
        // The scaled speed lasts for this update only and is then put back, so it can never
        // add up frame after frame, and switching the option off takes effect at once.
        if (clip && Settings::GetSingleton().useVanillaWeaponSpeed.load()) {
            const auto* name = clip->animationName.c_str();
            if (name && AttackSpeedPolicy::IsAttackClip(name)) {
                static const RE::BSFixedString rightName{ "weaponSpeedMult" }, leftName{ "leftWeaponSpeedMult" };
                float right = 1.0f, left = 1.0f;
                auto* actor = Attacker(context);
                if (actor && actor->GetGraphVariableFloat(rightName, right)) {
                    const bool dual = actor->GetGraphVariableFloat(leftName, left) && DualWielding(*actor);
                    const float authored = clip->playbackSpeed;
                    const float multiplier = AttackSpeedPolicy::Multiplier(right, left, dual);
                    clip->playbackSpeed = authored * multiplier;
                    if (actor->IsPlayerRef() && clip->localTime <= 0.0f && timestep > 0.0f)
                        spdlog::debug("Attack speed: clip={} authored={:.3f} weapon={:.3f} dual={} final={:.3f}.",
                            name, authored, multiplier, dual, clip->playbackSpeed);
                    original(clip, context, timestep);
                    clip->playbackSpeed = authored;
                    return;
                }
            }
        }
        original(clip, context, timestep);
    }
}

bool AttackSpeed::StoodDown() { return stoodDown; }

void AttackSpeed::Install()
{
    if (original || stoodDown) return;
    if (GetModuleHandleW(L"weaponspeedmultFix.dll")) {
        stoodDown = true;  // Both together would apply the weapon speed twice.
        spdlog::info("Attack speed: Ultimate Attack Speed Fix is loaded; the built-in option stays inactive.");
        return;
    }
    REL::Relocation<std::uintptr_t> table{ RE::VTABLE_hkbClipGenerator[0] };
    // Known before the hook goes live: an animation may update during the write.
    original = *reinterpret_cast<UpdateFn*>(table.address() + 5 * sizeof(void*));
    table.write_vfunc(5, Update);
    spdlog::info("Attack speed installed: vanilla weapon speed={}.", Settings::GetSingleton().useVanillaWeaponSpeed.load());
}
