#include "PCH.h"
#include "AttackType.h"
#include "AttackKind.h"
#include "JumpOwnership.h"
#include <chrono>
#include <mutex>

namespace
{
    using Data = RE::NiPointer<RE::BGSAttackData>;

    std::mutex lock;
    AttackGuard guard;
    Data replaced[2];  // Last data taken away, by power flag: a queued attack may be about to need it.
    AttackKind lastKind = AttackKind::kNone;  // For the log: a hit can be reported just after recovery.

    std::int64_t Now()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    Data* Slot(RE::PlayerCharacter& player)
    {
        auto* process = player.GetActorRuntimeData().currentProcess;
        return process && process->high ? &process->high->attackData : nullptr;
    }

    bool Power(const Data& data) { return data && data->data.flags.any(RE::AttackData::AttackFlag::kPowerAttack); }

    Data Find(const RE::BGSAttackDataForm* form, const char* name)
    {
        if (!form || !form->attackDataMap) return nullptr;
        const auto& map = form->attackDataMap->attackDataMap;
        const auto it = map.find(RE::BSFixedString(name));
        return it != map.end() ? it->second : nullptr;
    }

    Data Correct(RE::PlayerCharacter& player, AttackKind kind)
    {
        if (auto& data = replaced[IsPower(kind)]) return std::exchange(data, nullptr);
        int right = 0, left = 0;
        player.GetGraphVariableInt("iRightHandType", right);
        player.GetGraphVariableInt("iLeftHandType", left);
        const bool dual = right >= 1 && right <= 4 && left >= 1 && left <= 4;
        for (const char* name : DataNames(kind, dual)) {
            auto data = Find(player.GetActorBase(), name);
            if (!data) data = Find(player.GetRace(), name);
            if (data && Power(data) == IsPower(kind)) return data;
        }
        return nullptr;
    }

    void Log(RE::PlayerCharacter& player, std::string_view moment, AttackKind kind)
    {
        const auto* slot = Slot(player);
        const Data data = slot ? *slot : nullptr;
        spdlog::debug("Attack data: {} playing={} data='{}' power={} stamina={:.0f} {}", moment, KindName(kind),
            data ? data->event.c_str() : "", Power(data), player.AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina),
            kind == AttackKind::kNone ? "-" : !data ? "NO DATA" : Power(data) == IsPower(kind) ? "match" : "MISMATCH");
    }

    void Protect(RE::PlayerCharacter& player)
    {
        std::unique_lock hold(lock);
        const auto now = Now();
        if (!guard.Protects(now)) return;
        const auto kind = guard.kind;
        // Until the jump owner lets go; a refused jump attack never had it.
        if (IsJump(kind) && !JumpOwnership::IsActive(player)) {
            guard.kind = AttackKind::kNone;
            return;
        }
        auto* slot = Slot(player);
        if (player.IsInKillMove() || !slot || !guard.Wrong(*slot != nullptr, Power(*slot))) return;
        const auto data = Correct(player, kind);
        if (!data) return;
        const std::string before = *slot ? (*slot)->event.c_str() : "none";
        if (*slot) replaced[Power(*slot)] = *slot;
        *slot = data;
        const auto age = now - guard.since;
        hold.unlock();
        spdlog::debug("Attack data: CORRECTED playing={} '{}' -> '{}' at {} ms.", KindName(kind), before, data->event.c_str(), age);
    }

    struct UpdateHook
    {
        static void thunk(RE::PlayerCharacter* player, float delta)
        {
            // Before the update, so that this frame's hits already see the right data; after, for the next events.
            Protect(*player);
            original(player, delta);
            Protect(*player);
        }
        static inline REL::Relocation<decltype(thunk)> original;
    };

    class HitSink final : public RE::BSTEventSink<RE::TESHitEvent>
    {
        RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* event, RE::BSTEventSource<RE::TESHitEvent>*) override
        {
            if (event && event->cause && event->cause->IsPlayerRef() && !event->projectile) {
                std::unique_lock hold(lock);
                const auto kind = guard.kind != AttackKind::kNone ? guard.kind : lastKind;
                hold.unlock();
                const bool power = event->flags.any(RE::TESHitEvent::Flag::kPowerAttack);
                const bool bash = event->flags.any(RE::TESHitEvent::Flag::kBashAttack);
                // The game never sets the power flag for objects, so only hits on actors can be judged.
                const bool actor = event->target && event->target->Is(RE::FormType::ActorCharacter);
                spdlog::debug("Attack data: LANDED playing={} power={} bash={} source={:08X} target={} {}", KindName(kind), power, bash,
                    event->source, actor ? "actor" : "object",
                    bash || !actor || kind == AttackKind::kNone ? "-" : power == IsPower(kind) ? "match" : "MISMATCH");
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

void AttackType::Install()
{
    static HitSink sink;
    static bool installed = false;
    if (installed) return;
    REL::Relocation<std::uintptr_t> table{ RE::VTABLE_PlayerCharacter[0] };
    constexpr std::size_t index = 0xAD;  // Actor::Update
    UpdateHook::original = *reinterpret_cast<std::uintptr_t*>(table.address() + index * sizeof(void*));
    table.write_vfunc(index, UpdateHook::thunk);
    if (auto* events = RE::ScriptEventSourceHolder::GetSingleton()) events->AddEventSink<RE::TESHitEvent>(&sink);
    installed = true;
    spdlog::info("Attack type guard installed: ADTF loaded={}.", GetModuleHandleW(L"AttackDataTransitionFix.dll") != nullptr);
}

void AttackType::OnAnimation(RE::PlayerCharacter& player, std::string_view tag)
{
    std::unique_lock hold(lock);
    guard.OnAnimation(tag, Now());
    const auto kind = guard.kind;
    const bool started = KindStartedBy(tag) != AttackKind::kNone;
    if (started) lastKind = kind;
    hold.unlock();
    if (started) {
        Protect(player);
        std::lock_guard again(lock);
        replaced[0] = replaced[1] = nullptr;  // Only the attack that follows may use it.
    }
    if (started || tag == "HitFrame") Log(player, started ? "start" : "hit frame", kind);
}

void AttackType::OnJumpAttack(RE::PlayerCharacter& player, bool power)
{
    if (!JumpOwnership::IsActive(player)) return;
    {
        std::lock_guard hold(lock);
        guard.Start(power ? AttackKind::kJumpPower : AttackKind::kJump, Now());
        lastKind = guard.kind;
        replaced[0] = replaced[1] = nullptr;
    }
    Protect(player);
    Log(player, "start", power ? AttackKind::kJumpPower : AttackKind::kJump);
}

void AttackType::OnLoopRelease()
{
    std::lock_guard hold(lock);
    guard.LoopReleased(Now());
}

void AttackType::OnPress(RE::PlayerCharacter& player, bool power)
{
    std::unique_lock hold(lock);
    const auto kind = guard.kind;
    hold.unlock();
    Log(player, power ? "power pressed" : "normal pressed", kind);
}
