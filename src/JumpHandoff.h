#pragma once
#include "Runtime.h"

// Read-only inspection of the runtime clones used by the 1.6.1170 trace.
// No hooks, graph-variable getters, cached clone pointers, or graph mutations.
namespace JumpHandoff
{
    struct Snapshot
    {
        int rootState{ -1 };
        bool defaultActive{};
        bool ready1HM{};

        bool Ready() const { return rootState == 14 && defaultActive && ready1HM; }
        bool AirborneOwner() const { return rootState >= 0 && rootState <= 3; }
    };

    inline Snapshot Read(RE::PlayerCharacter& player)
    {
        Snapshot result;
        // The runtime layout and state identities were verified on these executables.
        if (!Runtime::HooksVerified()) return result;
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if (!player.GetAnimationGraphManager(manager) || !manager) return result;
        RE::BSSpinLockGuard lock(manager->GetRuntimeData().updateLock);
        const auto index = manager->GetRuntimeData().activeGraph;
        if (index >= manager->graphs.size()) return result;
        const auto& animation = manager->graphs[index];
        if (!animation || animation->holder != &player) return result;
        const auto* graph = animation->behaviorGraph;
        if (!graph || !graph->activeNodes) return result;
        const auto& nodes = *graph->activeNodes;
        if (nodes.size() < 0 || nodes.size() > 16384) return result;
        static REL::Relocation<std::uintptr_t> machineVtable{ RE::VTABLE_hkbStateMachine[0] };
        for (const auto& entry : nodes) {
            const auto* node = entry.nodeClone;
            if (!node || *reinterpret_cast<const std::uintptr_t*>(node) != machineVtable.address()) continue;
            const auto* machine = static_cast<const RE::hkbStateMachine*>(node);
            if (!machine->isActive) continue;
            const char* name = node->name.c_str();
            if ((!name || !*name) && entry.nodeTemplate) name = entry.nodeTemplate->name.c_str();
            if (!name) continue;
            const std::string_view label(name);
            if (label == "RootBehaviorGraph") result.rootState = machine->currentStateID;
            else if (label == "Default_Behavior" && machine->currentStateID == 1) result.defaultActive = true;
            else if (label == "1HM_Behavior" && machine->currentStateID == 0) result.ready1HM = true;
        }
        return result;
    }
}
