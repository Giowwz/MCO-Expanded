#include "PCH.h"
#include "AttackKeys.h"
#include "InputKeys.h"
#include "NativeAction.h"
#include "PerklessBash.h"
#include "Settings.h"
#include <Windows.h>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
    using AttackKeys::Kind;

    constexpr RE::FormID kNormalAction = 0x13005, kPowerAction = 0x13383, kDualPowerAction = 0x2E2F7;
    constexpr RE::FormID kDualPowerRoot = 0x2E2F8;  // The idle record every dual wield power attack goes through.
    constexpr int kBashPreparation = 200;  // Milliseconds from the bash to its power version.

    bool active = false;
    AttackKeys::ImmediateBash immediateBash{};
    std::mutex lock;
    AttackKeys::Queue queue;
    AttackKeys::EarlyWeaponArt earlyArt;
    std::array<std::atomic<Kind>, 282> claims{};  // By key: what its last press was.

    std::int64_t Now()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // MCO plays its weapon art as the game's dual wield power attack; its plugin lifts the two weapon requirement.
    RE::FormID ActionFor(Kind kind) { return kind == Kind::kWeaponArt ? kDualPowerAction : kPowerAction; }
    const char* Name(Kind kind) { return kind == Kind::kWeaponArt ? "weapon art" : "power attack"; }

    bool CanAct(RE::PlayerCharacter& player)
    {
        return player.Is3DLoaded() && !player.IsInKillMove() &&
            player.AsActorState()->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal;  // Riding counts as sitting.
    }

    // On the attack and block buttons a second key means our attacks only where they exist: melee weapon or fists, drawn.
    bool MeleeReady(RE::PlayerCharacter& player, bool blockButton)
    {
        if (!CanAct(player) || player.AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn) return false;
        const auto fits = [](const RE::TESForm* form) {
            if (!form) return true;
            const auto* weapon = form->As<RE::TESObjectWEAP>();
            return weapon && !weapon->IsBow() && !weapon->IsCrossbow() && !weapon->IsStaff();
        };
        const auto* left = player.GetEquippedObject(true);
        return fits(player.GetEquippedObject(false)) &&
            (!blockButton || fits(left) || left->Is(RE::FormType::Armor) || left->Is(RE::FormType::Light));
    }

    // The checks to skip so a weapon art also works with a shield or torch next to a melee weapon. Empty otherwise.
    std::vector<const void*> ShieldChecks(RE::PlayerCharacter& player)
    {
        std::vector<const void*> checks;
        const auto* right = player.GetEquippedObject(false);
        const auto* left = player.GetEquippedObject(true);
        const auto* weapon = right ? right->As<RE::TESObjectWEAP>() : nullptr;
        if (!weapon || weapon->IsBow() || weapon->IsCrossbow() || weapon->IsStaff() ||
            !left || !(left->Is(RE::FormType::Armor) || left->Is(RE::FormType::Light))) return checks;
        const auto* root = RE::TESForm::LookupByID<RE::TESIdleForm>(kDualPowerRoot);
        for (const auto* item = root ? root->conditions.head : nullptr; item; item = item->next) {
            const auto& data = item->data;
            if (data.object == RE::CONDITIONITEMOBJECT::kSelf && !data.flags.global && AttackKeys::TurnsDownShieldOrTorch(
                    data.functionData.function == RE::FUNCTION_DATA::FunctionID::kGetEquippedItemType,
                    static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(data.functionData.params[0])),
                    data.flags.opCode == RE::CONDITION_ITEM_DATA::OpCode::kNotEqualTo, data.comparisonValue.f)) checks.push_back(item);
        }
        return checks;
    }

    template <class Task>
    void Later(int milliseconds, Task task)
    {
        std::thread([milliseconds, task] {
            std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
            SKSE::GetTaskInterface()->AddTask(task);
        }).detach();
    }

    void Submit(Kind kind)
    {
        SKSE::GetTaskInterface()->AddTask([kind] {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* action = RE::TESForm::LookupByID<RE::BGSAction>(ActionFor(kind));
            if (!player || !action || !CanAct(*player)) return;
            const auto checks = kind == Kind::kWeaponArt ? ShieldChecks(*player) : std::vector<const void*>{};
            std::size_t skipped = 0;
            const bool accepted = [&] {
                // Only for this request and this player; the record itself is never changed.
                PerklessBash::Scope scope(player, checks);
                const bool result = NativeAction(*player, action);
                skipped = scope.Hits();
                return result;
            }();
            {
                std::lock_guard hold(lock);
                queue.Result(kind, accepted, Now());
            }
            spdlog::debug("Attack key: {} requested, accepted by the game={}.", Name(kind), accepted);
            if (!checks.empty()) spdlog::debug("Attack key: weapon art with a shield or torch: checks found={}, skipped={}.", checks.size(), skipped);
        });
    }

    void SubmitBashThenPower()
    {
        SKSE::GetTaskInterface()->AddTask([] {
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* action = RE::TESForm::LookupByID<RE::BGSAction>(kNormalAction);
            if (!player || !action || !CanAct(*player)) return;
            const bool accepted = NativeAction(*player, action);
            spdlog::debug("Attack key: normal action before a delayed power attack, accepted by the game={}.", accepted);
        });
        Later(kBashPreparation, [] { Submit(Kind::kPower); });
    }

    // MCO keeps this on from the start of an attack until it has faded out.
    bool RotationLocked(RE::PlayerCharacter& player)
    {
        bool locked = false;
        return player.GetGraphVariableBool("bAllowRotation", locked) && locked;
    }

    void WatchEarlyArt()
    {
        Later(AttackKeys::EarlyWeaponArt::kStep, [] {
            using Next = AttackKeys::EarlyWeaponArt::Next;
            auto* player = RE::PlayerCharacter::GetSingleton();
            auto* ui = RE::UI::GetSingleton();
            const bool lost = !player || !CanAct(*player) || player->IsBlocking() || (ui && ui->GameIsPaused()) ||
                player->AsActorState()->GetWeaponState() != RE::WEAPON_STATE::kDrawn;
            const bool ready = !lost && !AttackKeys::Attacking(*player) && !RotationLocked(*player);
            std::unique_lock hold(lock);
            const auto next = earlyArt.Look(ready, lost, Now());
            const auto waited = Now() - earlyArt.since;
            hold.unlock();
            if (next == Next::kLookAgain) WatchEarlyArt();
            else if (next == Next::kAsk) {
                spdlog::debug("Attack key: weapon art pressed {} ms ago, while an attack was ending; asking again.", waited);
                Submit(Kind::kWeaponArt);
            }
        });
    }

    struct ButtonHook
    {
        static void thunk(RE::AttackBlockHandler* handler, RE::ButtonEvent* event, RE::PlayerControlsData* data)
        {
            static AttackKeys::BlockRelease release;  // Input arrives on one thread.
            bool withheld = event && (AttackKeys::Combo(*event) != Kind::kNone || Withhold(*event));
            const auto* controls = RE::UserEvents::GetSingleton();
            if (event && controls && event->QUserEvent() == controls->leftAttack) {
                const bool filtered = withheld;
                withheld = release.Withhold(filtered, event->IsUp());
                if (filtered && !withheld) spdlog::debug("Attack key: block released during an attack; the game is told.");
            }
            if (withheld) return;
            original(handler, event, data);
        }

        static bool Withhold(RE::ButtonEvent& event)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            const auto* controls = RE::UserEvents::GetSingleton();
            if (!player || !controls || !CanAct(*player)) return false;
            if (const auto* form = player->GetEquippedObject(false)) {
                const auto* weapon = form->As<RE::TESObjectWEAP>();
                if (!weapon || weapon->IsBow() || weapon->IsCrossbow() || weapon->IsStaff()) return false;
            }
            const bool attack = event.QUserEvent() == controls->rightAttack;
            const bool block = event.QUserEvent() == controls->leftAttack;
            if (attack && event.IsUp()) player->NotifyAnimationGraph("attackRelease");
            static const auto* delay = RE::GetINISetting("fInitialPowerAttackDelay:Controls");
            return AttackKeys::Withheld(attack, block, event.IsHeld(), event.HeldDuration(), delay ? delay->GetFloat() : 0.3f,
                AttackKeys::Attacking(*player), Settings::GetSingleton().powerAttackKey.load() != 0);
        }
        static inline REL::Relocation<decltype(thunk)> original;
    };
}

bool AttackKeys::OtherModLoaded() { return GetModuleHandleW(L"OneClickPowerAttack.dll") != nullptr; }
bool AttackKeys::Active() { return active; }

bool AttackKeys::Attacking(RE::PlayerCharacter& player)
{
    const auto state = player.AsActorState()->GetAttackState();
    return state >= RE::ATTACK_STATE_ENUM::kDraw && state <= RE::ATTACK_STATE_ENUM::kBash;
}

bool AttackKeys::Held(std::uint32_t key) { return InputKeys::Held(key); }

bool AttackKeys::IsAttackButton(std::uint32_t key)
{
    const auto* controls = RE::UserEvents::GetSingleton();
    if (!controls || !key) return false;
    for (const auto device : { RE::INPUT_DEVICE::kKeyboard, RE::INPUT_DEVICE::kMouse, RE::INPUT_DEVICE::kGamepad })
        if (InputKeys::Mapped(controls->rightAttack.c_str(), device) == key) return true;
    return false;
}

AttackKeys::Kind AttackKeys::Combo(const RE::ButtonEvent& event)
{
    const auto key = InputKeys::Unified(event);
    if (!active || !key || *key >= claims.size()) return Kind::kNone;
    if (!event.IsDown()) return claims[*key].load();
    auto kind = Kind::kNone;
    auto* player = RE::PlayerCharacter::GetSingleton();
    const auto* controls = RE::UserEvents::GetSingleton();
    if (player && controls) {
        const auto& settings = Settings::GetSingleton();
        const auto held = [](const Binding& binding) { return binding.modifier > 0 && InputKeys::Held(static_cast<std::uint32_t>(binding.modifier)); };
        const auto power = settings.enablePower ? settings.PowerBinding() : Binding{}, art = settings.WeaponArtBinding();
        kind = Combo(*key, power, art, held(power), held(art));
        const auto control = [&](const RE::BSFixedString& name) {
            return event.QUserEvent() == name || InputKeys::Mapped(name.c_str(), event.GetDevice()) == *key;
        };
        const bool block = control(controls->leftAttack);
        if (kind != Kind::kNone && (block || control(controls->rightAttack)) && !MeleeReady(*player, block)) kind = Kind::kNone;
    }
    claims[*key].store(kind);
    return kind;
}

bool AttackKeys::Claimed(std::uint32_t key) { return active && key < claims.size() && claims[key].load() != Kind::kNone; }

bool AttackKeys::IsPowerKey(const RE::ButtonEvent& event)
{
    const auto key = InputKeys::Unified(event);
    if (!key) return false;
    const auto binding = Settings::GetSingleton().PowerBinding();
    if (active && binding.modifier >= 0) return Combo(event) == Kind::kPower;
    return binding.key != 0 && binding.key == *key && Combo(event) != Kind::kWeaponArt;
}

void AttackKeys::Install(ImmediateBash bash)
{
    if (active) return;
    if (OtherModLoaded()) {
        spdlog::info("Attack keys: One Click Power Attack is loaded and handles them; the built-in keys stay inactive.");
        return;
    }
    immediateBash = bash;
    // The game's pause between two power attacks would refuse a power attack chained from another.
    auto* settings = RE::GameSettingCollection::GetSingleton();
    if (auto* cooldown = settings ? settings->GetSetting("fPowerAttackCoolDownTime") : nullptr) cooldown->data.f = 0.0f;
    // 1.7.99 added two functions before this one.
    const auto index = REL::VersionShift(0x4, RE::PlayerInputHandler::kAE1799AddedVFuncCount, SKSE::RUNTIME_SSE_1_7_99);
    REL::Relocation<std::uintptr_t> table{ RE::VTABLE_AttackBlockHandler[0] };
    ButtonHook::original = *reinterpret_cast<std::uintptr_t*>(table.address() + index * sizeof(void*));
    table.write_vfunc(index, ButtonHook::thunk);
    active = true;
    spdlog::info("Attack keys installed.");
}

void AttackKeys::Press(RE::PlayerCharacter& player, Kind kind)
{
    if (!active || kind == Kind::kNone || !CanAct(player)) return;
    if (kind == Kind::kPower) {
        bool jumping = false;
        player.GetGraphVariableBool("bInJumpState", jumping);
        if (jumping || player.IsBlocking()) {
            const auto binding = Settings::GetSingleton().PowerBinding();
            if (!immediateBash || !immediateBash(binding.key, binding.modifier)) SubmitBashThenPower();
            return;
        }
    }
    bool firstPerson = false;
    player.GetGraphVariableBool("IsFirstPerson", firstPerson);
    std::unique_lock hold(lock);
    if (kind == Kind::kPower) earlyArt.Cancel();  // The newer press counts.
    // Asked now as well: with two one-handed weapons a combo can go straight into the weapon art.
    const bool watch = kind == Kind::kWeaponArt && !firstPerson && (Attacking(player) || RotationLocked(player)) && earlyArt.Press(Now());
    hold.unlock();
    if (watch) WatchEarlyArt();
    Submit(kind);
}

void AttackKeys::OtherPress()
{
    std::unique_lock hold(lock);
    const bool dropped = std::exchange(earlyArt.waiting, false);
    hold.unlock();
    if (dropped) spdlog::debug("Attack key: the waiting weapon art was dropped, another key was pressed.");
}

void AttackKeys::OnAnimation(std::string_view tag)
{
    if (!active) return;
    std::unique_lock hold(lock);
    const auto kind = queue.OnAnimation(tag, Now());
    earlyArt.OnAnimation(tag);
    hold.unlock();
    if (kind != Kind::kNone) Submit(kind);
}
