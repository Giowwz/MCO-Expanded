#include "PCH.h"
#include "JumpOwnership.h"
#include "JumpOwnershipPolicy.h"
#include "JumpDiagnostics.h"
#include "JumpHandoff.h"
#include "EarlyAttack.h"
#include <chrono>
#include <mutex>
#include <unordered_map>
#include "Runtime.h"

namespace JumpOwnership
{
    namespace
    {
        using Machine = RE::hkbStateMachine;
        using Context = RE::hkbContext;
        // Verified AE 1.6.1170 slot-6 ABI (CommonLib's by-value declaration is wrong).
        using EventFn = void (*)(Machine*, const Context&, const RE::hkbEvent*);
        using LifeFn = void (*)(Machine*, const Context&);
        using UpdateFn = void (*)(Machine*, const Context&, float);
        EventFn originalEvent{};
        LifeFn originalActivate{}, originalDeactivate{};
        UpdateFn originalUpdate{};

        struct Owner
        {
            Lifetime lifetime;
            RE::hkbCharacter* character{}; // Identity only; never dereferenced from stored state.
            Machine* attackMachine{}; // Identity of the owned clone, not an outgoing blend clone.
            bool restorationPending{};
            std::uint64_t generation{};
            std::unordered_set<std::string> loggedDeferrals;
            std::unordered_set<std::string> loggedRouting;
        };
        std::mutex mutex;
        std::unordered_map<RE::FormID, Owner> owners;
        std::uint64_t nextGeneration{};
        std::unordered_map<const RE::hkbCharacter*, EarlyAttack> early;  // Player graphs, by identity.

        std::int64_t Now()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        RE::PlayerCharacter* Player(const Context& context)
        {
            if (!context.character) return nullptr;
            auto* graph = reinterpret_cast<RE::BShkbAnimationGraph*>(
                reinterpret_cast<std::byte*>(context.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
            auto* player = RE::PlayerCharacter::GetSingleton();
            return player && graph->holder == player ? player : nullptr;
        }
        std::string_view Name(const RE::hkbNode* node)
        {
            const auto* name = node ? node->name.c_str() : nullptr;
            return name ? std::string_view(name) : std::string_view{};
        }
        std::string_view MachineName(Machine* machine, const Context& context)
        {
            const auto direct = Name(machine);
            if (!direct.empty() || !context.character) return direct;
            const auto* animation = reinterpret_cast<const RE::BShkbAnimationGraph*>(
                reinterpret_cast<const std::byte*>(context.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
            if (animation->behaviorGraph && animation->behaviorGraph->activeNodes)
                for (const auto& node : *animation->behaviorGraph->activeNodes)
                    if (node.nodeClone == machine) return Name(node.nodeTemplate);
            return {};
        }
        std::string_view EventName(const Context& context, const RE::hkbEvent* event)
        {
            if (!event || !context.behavior || !context.behavior->data || !context.behavior->data->stringData) return {};
            const auto& names = context.behavior->data->stringData->eventNames;
            const auto id = static_cast<int>(event->id);
            if (id < 0 || id >= names.size()) return {};
            const auto* text = names[id].c_str();
            return text ? std::string_view(text) : std::string_view{};
        }
        bool SameMachineTemplateSender(Machine* machine, const Context& context, const RE::hkbEvent* event)
        {
            const auto* sender = JumpDiagnostics::OriginalSender(context, event);
            if (!sender || !context.character) return false;
            const auto* animation = reinterpret_cast<const RE::BShkbAnimationGraph*>(
                reinterpret_cast<const std::byte*>(context.character) - offsetof(RE::BShkbAnimationGraph, characterInstance));
            const auto* graph = animation->behaviorGraph;
            if (!graph || !graph->activeNodes) return false;
            for (const auto& node : *graph->activeNodes)
                if (node.nodeClone == machine) return node.nodeTemplate == sender;
            return false;
        }
        bool Owned(RE::PlayerCharacter& player, const Context& context)
        {
            std::lock_guard lock(mutex);
            const auto it = owners.find(player.GetFormID());
            return it != owners.end() && it->second.character == context.character && it->second.lifetime.jumpAttackActive;
        }
        void ObserveLanding(RE::PlayerCharacter& player, const Context& context)
        {
            const bool midair = player.IsInMidair();
            bool changed = false;
            {
                std::lock_guard lock(mutex);
                const auto it = owners.find(player.GetFormID());
                if (it != owners.end() && it->second.character == context.character)
                    changed = it->second.lifetime.ObserveLanding(midair);
            }
            if (changed) JumpDiagnostics::Note("JumpOwnership actor={:08X}: physical landing while attack active; pendingLanding=1 (IsInMidair=0).", player.GetFormID());
        }
        void Release(RE::PlayerCharacter& player, const Context& context, std::string_view reason, bool restore)
        {
            ObserveLanding(player, context);
            std::uint64_t generation{};
            bool pending{};
            {
                std::lock_guard lock(mutex);
                const auto it = owners.find(player.GetFormID());
                if (it == owners.end() || it->second.character != context.character || !it->second.lifetime.End()) return;
                generation = it->second.generation;
                pending = it->second.lifetime.pendingLanding;
                it->second.restorationPending = restore;
                if (!restore) it->second.lifetime.ConsumeLanding();
            }
            JumpDiagnostics::Note("JumpOwnership actor={:08X}: jumpAttackActive=0 release={} pendingLanding={} restore={}.",
                player.GetFormID(), reason, pending, restore);
            if (!restore) {
                if (pending) JumpDiagnostics::Note("JumpOwnership actor={:08X}: pendingLanding consumed by interruption; no locomotion replay.", player.GetFormID());
                return;
            }
            const auto handle = player.GetHandle();
            // Never re-enter graph dispatch from a Havok state-machine callback.
            SKSE::GetTaskInterface()->AddTask([handle, generation] {
                const auto actor = handle.get();
                auto* current = RE::PlayerCharacter::GetSingleton();
                if (!actor || actor.get() != current || !current->Is3DLoaded()) return;
                bool pending = false;
                {
                    std::lock_guard lock(mutex);
                    const auto it = owners.find(current->GetFormID());
                    if (it == owners.end() || it->second.generation != generation || it->second.lifetime.jumpAttackActive || !it->second.restorationPending) return;
                    pending = it->second.lifetime.ConsumeLanding();
                    it->second.restorationPending = false;
                    // Claim this one-shot restoration before calling into the engine.
                    it->second.generation = ++nextGeneration;
                }
                const auto snapshot = JumpHandoff::Read(*current);
                if (snapshot.rootState != 14 || !snapshot.defaultActive || current->IsDead() || current->IsInKillMove()) {
                    JumpDiagnostics::Note("JumpOwnership actor={:08X}: pendingLanding consume={} restoration cancelled; root={}.", current->GetFormID(), pending, snapshot.rootState);
                    return;
                }
                const bool midair = current->IsInMidair();
                // LandEnd is the existing route to the appropriate Default substate;
                // don't replay JumpLand + JumpLandEnd or synthesize ground contact.
                const char* event = midair ? "JumpFall" : "JumpLandEnd";
                const bool sent = current->NotifyAnimationGraph(event);
                JumpDiagnostics::Note("JumpOwnership actor={:08X}: pendingLanding consume={} restore={} IsInMidair={} result={}.",
                    current->GetFormID(), pending, event, midair, sent);
            });
        }
        // The player has a graph for each camera; only the visible one speaks for the player.
        bool IsActiveGraph(RE::PlayerCharacter& player, const RE::hkbCharacter* character)
        {
            RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
            if (!player.GetAnimationGraphManager(manager) || !manager) return false;
            RE::BSSpinLockGuard lock(manager->GetRuntimeData().updateLock);
            const auto index = manager->GetRuntimeData().activeGraph;
            return index < manager->graphs.size() && manager->graphs[index] && &manager->graphs[index]->characterInstance == character;
        }
        void SendEarlyAttack(std::string event, const RE::hkbCharacter* character)
        {
            // Never re-enter graph dispatch from a Havok state-machine callback.
            SKSE::GetTaskInterface()->AddTask([event = std::move(event), character] {
                auto* player = RE::PlayerCharacter::GetSingleton();
                if (!player || !player->Is3DLoaded() || !IsActiveGraph(*player, character)) return;
                bool firstPerson = false, airborne = false, bashing = false;
                player->GetGraphVariableBool("IsFirstPerson", firstPerson);
                player->GetGraphVariableBool("bInJumpState", airborne);
                player->GetGraphVariableBool("IsBashing", bashing);
                const auto* state = player->AsActorState();
                // In first person the graph the player sees has already accepted the press.
                if (firstPerson || airborne || bashing || player->IsBlocking() || player->IsInMidair() || player->IsInKillMove() ||
                    player->IsDead() || state->IsSprinting() || state->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
                    state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) {
                    spdlog::debug("Early attack: '{}' dropped; the player is doing something else.", event);
                    return;
                }
                const bool sent = player->NotifyAnimationGraph(event);
                spdlog::debug("Early attack: '{}' sent after the fade, result={}.", event, sent);
            });
        }
        // Keeps the state of the attack machines after each call that can change it.
        void Observe(Machine* machine, const Context& context, std::string_view name, int fadesBefore, std::string_view start = {}, bool graphStop = false)
        {
            const bool root = name == "1HM_Behavior";
            if (!root && !EarlyAttack::IsAttackMachine(name)) return;
            bool refused = false, cut = false;
            std::string event;
            {
                std::lock_guard lock(mutex);
                auto& state = early[context.character];
                if (root) {
                    cut = graphStop && state.Cut(machine->currentStateID, Now());
                    if (!cut) state.Root(machine->currentStateID);
                    refused = !start.empty() && state.Refused(start, Now());
                    if (refused || cut) event = state.pending;
                } else state.Attack(machine->activeTransitions.size() > fadesBefore, start, Now());
            }
            if (refused) spdlog::debug("Early attack: '{}' pressed while the last attack fades; waiting for the fade.", event);
            if (cut) spdlog::debug("Early attack: '{}' cut short by the end of the last attack; waiting for the fade.", event);
        }
        void Activate(Machine* machine, const Context& context)
        {
            originalActivate(machine, context);
            JumpDiagnostics::Activated(machine, context);
            auto* player = Player(context);
            if (player) {
                const auto name = MachineName(machine, context);
                if (name == "1HM_Behavior") Observe(machine, context, name, 0);
                if (name == "1HM_AttackBehavior") {
                    std::lock_guard lock(mutex);
                    early[context.character].attacks.insert(machine);
                }
            }
            if (!player || MachineName(machine, context) != "1HM_AttackBehavior" || !machine->isActive ||
                (machine->currentStateID != 410 && machine->currentStateID != 415)) return;
            bool began = false;
            {
                std::lock_guard lock(mutex);
                auto& owner = owners[player->GetFormID()];
                began = owner.lifetime.Begin(machine->currentStateID);
                if (began) { owner.character = context.character; owner.generation = ++nextGeneration; owner.restorationPending = false; owner.loggedDeferrals.clear(); owner.loggedRouting.clear(); }
                if (owner.character == context.character) owner.attackMachine = machine;
            }
            if (began) JumpDiagnostics::Note("JumpOwnership actor={:08X}: jumpAttackActive=1 state={} IsInMidair={}.",
                player->GetFormID(), machine->currentStateID, player->IsInMidair());
        }
        void Event(Machine* machine, const Context& context, const RE::hkbEvent* event)
        {
            JumpDiagnostics::StateEvent(machine, context, event, false);
            struct After {
                Machine* machine; const Context& context; const RE::hkbEvent* event;
                ~After() { JumpDiagnostics::StateEvent(machine, context, event, true); }
            } after{ machine, context, event };
            auto* player = Player(context);
            if (!player) { originalEvent(machine, context, event); return; }
            const auto machineName = MachineName(machine, context);
            const auto name = EventName(context, event);
            const bool external = JumpDiagnostics::KnownExternal(context, event);
            const bool start = external && EarlyAttack::IsChain(name);
            if (start) {
                std::lock_guard lock(mutex);
                const auto it = early.find(context.character);
                if (it != early.end() && it->second.Blocks(machineName, name)) return;
            }
            // Runs on every way out below.
            struct Observer {
                Machine* machine; const Context& context; std::string_view machineName, start; bool graphStop; int fades;
                ~Observer() { Observe(machine, context, machineName, fades, start, graphStop); }
            } observer{ machine, context, machineName, start ? name : std::string_view{}, !external && name == "attackStop",
                machine->activeTransitions.size() };
            if (!Owned(*player, context)) {
                // A natural locomotion transition may win before the release task.
                // In that case let it run and cancel our redundant restoration.
                if (machineName == "RootBehaviorGraph" && ReplacesRootAnimation(name)) {
                    bool cancelled = false, pending = false;
                    {
                        std::lock_guard lock(mutex);
                        const auto it = owners.find(player->GetFormID());
                        if (it != owners.end() && it->second.character == context.character && it->second.restorationPending) {
                            it->second.restorationPending = false;
                            pending = it->second.lifetime.ConsumeLanding();
                            it->second.generation = ++nextGeneration;
                            cancelled = true;
                        }
                    }
                    if (cancelled) JumpDiagnostics::Note("JumpOwnership actor={:08X}: pendingLanding consume={} natural restore={} supersedes task.", player->GetFormID(), pending, name);
                }
                originalEvent(machine, context, event);
                return;
            }
            if (OrdinaryAttackTarget(machineName, machine->currentStateID, name) &&
                JumpDiagnostics::KnownExternal(context, event)) {
                bool suppress = false, first = false;
                {
                    std::lock_guard lock(mutex);
                    const auto it = owners.find(player->GetFormID());
                    if (it != owners.end() && it->second.character == context.character && it->second.lifetime.jumpAttackActive) {
                        auto& owner = it->second;
                        suppress = GuardOrdinaryAttack(true, machineName, machine->currentStateID, name, true,
                            owner.lifetime.normalWindowOpen, owner.lifetime.powerWindowOpen);
                        // A native chain already accepted at this window must not
                        // compete with an additional queued held-normal request.
                        if (!suppress) owner.lifetime.CancelNormalHold();
                        const auto key = std::string(machineName) + ":" + std::string(name) + (suppress ? ":closed" : ":open");
                        first = owner.loggedRouting.emplace(key).second;
                    }
                }
                if (first) JumpDiagnostics::Note("Jump input routing: external {} {}: {} window {} at {} state={} actor={:08X}.",
                    name, suppress ? "suppressed" : "allowed", name == "attackStart" ? "normal" : "power",
                    suppress ? "closed" : "open", machineName, machine->currentStateID, player->GetFormID());
                if (suppress) { observer.start = {}; return; }
            }
            if (machineName == "RootBehaviorGraph") {
                ObserveLanding(*player, context);
                if (GuardRoot(true, machine->currentStateID, name)) {
                    // A transition guard at this machine only. The dispatcher still
                    // delivers the unmodified event to every other recipient.
                    bool first = false;
                    {
                        std::lock_guard lock(mutex);
                        first = owners.at(player->GetFormID()).loggedDeferrals.emplace(name).second;
                    }
                    if (first) JumpDiagnostics::Note("JumpOwnership actor={:08X}: root locomotion transition deferred event={} root=14 IsInMidair={} (first per ownership).", player->GetFormID(), name, player->IsInMidair());
                    return;
                }
            }
            // 1HM_Ready_State enter array emits attackStop with its state-machine
            // template as sender. It can arrive AFTER jump activation. It is not
            // the current clip's attack end; don't let it select Ready/Block.
            if (name == "attackStop" && GuardReadyCleanup(true, machineName, machine->currentStateID, name,
                SameMachineTemplateSender(machine, context, event))) {
                JumpDiagnostics::Note("JumpOwnership actor={:08X}: stale Ready-entry attackStop transition suppressed at 1HM (sender=1HM_Behavior).", player->GetFormID());
                return;
            }
            const int before = machine->currentStateID;
            originalEvent(machine, context, event);
            if (machineName == "1HM_Behavior") {
                if (ReleaseEvent(name)) Release(*player, context, name, true);
                else if (before == 10 && machine->currentStateID != 10)
                    Release(*player, context, name.empty() ? "1HM attack-state exit" : name, false);
            } else if (machineName == "RootBehaviorGraph" && machine->currentStateID != 14) {
                Release(*player, context, name.empty() ? "parent interruption" : name, false);
            }
        }
        void Update(Machine* machine, const Context& context, float timestep)
        {
            const int fades = machine->activeTransitions.size();
            originalUpdate(machine, context, timestep);
            auto* player = Player(context);
            if (!player) return;
            const auto name = MachineName(machine, context);
            Observe(machine, context, name, fades);
            if (name != "RootBehaviorGraph" || !Owned(*player, context)) return;
            ObserveLanding(*player, context);
            if (machine->currentStateID != 14) Release(*player, context, "parent update interruption", false);
        }
        void Deactivate(Machine* machine, const Context& context)
        {
            auto* player = Player(context);
            const auto name = player ? MachineName(machine, context) : std::string_view{};
            originalDeactivate(machine, context);
            if (name == "1HM_Behavior" || name == "1HM_AttackBehavior") {
                std::string start;
                {
                    std::lock_guard lock(mutex);
                    if (name == "1HM_Behavior") early.erase(context.character);
                    else if (const auto it = early.find(context.character); it != early.end()) start = it->second.Ended(machine, Now());
                }
                if (!start.empty()) SendEarlyAttack(std::move(start), context.character);
            }
            if (!player || MachineName(machine, context) != "1HM_AttackBehavior") return;
            bool ownedClone = false;
            {
                std::lock_guard lock(mutex);
                const auto it = owners.find(player->GetFormID());
                ownedClone = it != owners.end() && it->second.character == context.character && it->second.attackMachine == machine;
            }
            if (ownedClone) Release(*player, context, "attack subtree deactivated", false);
        }
    }
    bool IsActive(const RE::Actor& actor)
    {
        std::lock_guard lock(mutex);
        const auto it = owners.find(actor.GetFormID());
        return it != owners.end() && it->second.lifetime.jumpAttackActive;
    }
    void OnAnimation(const RE::Actor& actor, std::string_view tag)
    {
        bool changed = false;
        {
            std::lock_guard lock(mutex);
            const auto it = owners.find(actor.GetFormID());
            if (it != owners.end()) {
                changed = it->second.lifetime.OnAnimation(tag);
                if (changed) it->second.loggedRouting.clear();
            }
        }
        if (changed) JumpDiagnostics::Note("Jump {} window {} actor={:08X}.",
            (tag == "MCO_WinOpen" || tag == "MCO_WinClose") ? "normal" : "power",
            (tag == "MCO_WinOpen" || tag == "MCO_PowerWinOpen") ? "OPEN" : "CLOSED", actor.GetFormID());
    }
    bool TakeNormalHold(const RE::Actor& actor, bool enabled, bool held, bool eligible)
    {
        std::lock_guard lock(mutex);
        const auto it = owners.find(actor.GetFormID());
        return it != owners.end() && it->second.lifetime.TakeNormalHold(enabled, held, eligible);
    }
    void CancelNormalHold(const RE::Actor& actor)
    {
        std::lock_guard lock(mutex);
        const auto it = owners.find(actor.GetFormID());
        if (it != owners.end() && it->second.lifetime.jumpAttackActive) it->second.lifetime.CancelNormalHold();
    }
    void Reset()
    {
        std::lock_guard lock(mutex);
        for (const auto& [actor, owner] : owners)
            if (owner.lifetime.jumpAttackActive || owner.lifetime.pendingLanding)
                JumpDiagnostics::Note("JumpOwnership actor={:08X}: jumpAttackActive=0 pendingLanding=0 release=game load/reset.", actor);
        owners.clear();
        early.clear();
        ++nextGeneration;
    }
    void Install()
    {
        if (!Runtime::HooksVerified()) return;
        static bool installed = false;
        if (installed) return;
        REL::Relocation<std::uintptr_t> table{ RE::VTABLE_hkbStateMachine[0] };
        originalActivate = reinterpret_cast<LifeFn>(table.write_vfunc(4, Activate));
        originalUpdate = reinterpret_cast<UpdateFn>(table.write_vfunc(5, Update));
        originalEvent = reinterpret_cast<EventFn>(table.write_vfunc(6, Event));
        originalDeactivate = reinterpret_cast<LifeFn>(table.write_vfunc(7, Deactivate));
        installed = true;
        spdlog::info("JumpOwnership installed: player per-actor lifetime, targeted root transition guards; movement and physics untouched.");
    }
}
