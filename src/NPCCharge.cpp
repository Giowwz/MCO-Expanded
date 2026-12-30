#include "PCH.h"
#include "NPCCharge.h"
#include "NPCChargeLevel.h"
#include "NPCLoop.h"
#include <chrono>
#include <cmath>
#include <random>
#include <thread>

// NPCs have no key to release. When one starts a three-level charge, choose the level here;
// the graph releases on reaching it. The variable stays 0 (level 1) without this plugin.
namespace
{
    using Sink = RE::BSTEventSink<RE::BSAnimationGraphEvent>;
    using Source = RE::BSTEventSource<RE::BSAnimationGraphEvent>;
    using ProcessFn = RE::BSEventNotifyControl (*)(Sink*, const RE::BSAnimationGraphEvent*, Source*);

    constexpr auto kLevel = "MCO_NPCChargeLevel";
    ProcessFn original{};

    // Charge levels annotated in the clip that just raised its charge start (0 if not found).
    // OAR and similar mods replace the binding, so this reads the animation actually playing.
    std::uint32_t LevelsInClip(RE::Actor& actor)
    {
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if (!actor.GetAnimationGraphManager(manager) || !manager) return 0;
        static REL::Relocation<std::uintptr_t> clips{ RE::VTABLE_hkbClipGenerator[0] };
        std::uint32_t best = 0;
        float bestDistance = 0.25f;  // Two charge clips can overlap while blending.
        for (const auto& animation : manager->graphs) {
            const auto* graph = animation ? animation->behaviorGraph : nullptr;
            if (!graph || !graph->activeNodes) continue;
            for (const auto& entry : *graph->activeNodes) {
                auto* node = entry.nodeClone;
                if (!node || *reinterpret_cast<std::uintptr_t*>(node) != clips.address()) continue;
                const auto* clip = static_cast<RE::hkbClipGenerator*>(node);
                if (!clip->binding || !clip->binding->animation) continue;
                std::uint32_t levels = 0;
                float distance = 1000.0f;
                for (const auto& track : clip->binding->animation->annotationTracks)
                    for (const auto& annotation : track.annotations) {
                        const auto* raw = annotation.text.c_str();
                        if (!raw) continue;
                        const std::string_view text(raw);
                        levels |= NPCChargeLevel::StageBit(text);
                        if (ChargeStage(text) == 0) distance = std::abs(clip->localTime - annotation.time);
                    }
                if (levels && distance < bestDistance) {
                    best = levels;
                    bestDistance = distance;
                }
            }
        }
        return best;
    }

    std::uint32_t Roll()
    {
        thread_local std::minstd_rand engine{ std::random_device{}() };
        return static_cast<std::uint32_t>(engine());
    }

    bool InLoop(RE::Actor& actor)
    {
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if (!actor.GetAnimationGraphManager(manager) || !manager) return false;
        static REL::Relocation<std::uintptr_t> clips{ RE::VTABLE_hkbClipGenerator[0] };
        RE::BSSpinLockGuard lock(manager->GetRuntimeData().updateLock);
        for (const auto& animation : manager->graphs) {
            const auto* graph = animation ? animation->behaviorGraph : nullptr;
            if (!graph || !graph->activeNodes) continue;
            for (const auto& entry : *graph->activeNodes) {
                auto* node = entry.nodeClone;
                if (!node || *reinterpret_cast<std::uintptr_t*>(node) != clips.address()) continue;
                const auto* name = node->name.c_str();
                if (name && NPCLoop::IsLoopClip(name)) return true;
            }
        }
        return false;
    }

    void LetGoAfter(int milliseconds, RE::ActorHandle handle, NPCLoop loop)
    {
        std::thread([=] {
            std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
            SKSE::GetTaskInterface()->AddTask([handle, loop]() mutable {
                const auto actor = handle.get();
                if (!actor || !actor->Is3DLoaded() || actor->IsDead()) return;
                auto* ui = RE::UI::GetSingleton();
                if (!ui || !ui->GameIsPaused()) {
                    const auto action = loop.Next(InLoop(*actor));
                    if (action == NPCLoop::Action::kStop) {
                        if (loop.sent) spdlog::debug("NPC loop charge ended: actor={:08X} requests={}.", actor->GetFormID(), loop.sent);
                        return;
                    }
                    if (action == NPCLoop::Action::kSend) {
                        const bool sent = actor->NotifyAnimationGraph("attackRelease");
                        if (loop.sent == 1) spdlog::debug("NPC loop charge released: actor={:08X} result={}.", actor->GetFormID(), sent);
                    }
                }
                LetGoAfter(NPCLoop::kStep, handle, loop);
            });
        }).detach();
    }

    void OnEvent(const RE::BSAnimationGraphEvent& event)
    {
        const auto* raw = event.tag.c_str();
        if (!raw || !event.holder) return;
        const std::string_view tag(raw);
        const bool attack = tag == "MCO_PowerAttackInitiate", loop = tag == "MCO_LoopEvent";
        if (!attack && !loop && ChargeStage(tag) != 0) return;
        auto* actor = event.holder->As<RE::Actor>();
        if (!actor || actor->IsPlayerRef()) return;
        if (loop) return LetGoAfter(NPCLoop::Hold(Roll()), actor->GetHandle(), {});
        if (attack) {  // A choice never outlives its attack: the next clip may have fewer levels.
            int level = 0;
            if (actor->GetGraphVariableInt(kLevel, level) && level != 0) actor->SetGraphVariableInt(kLevel, 0);
            return;
        }
        const auto levels = LevelsInClip(*actor);
        const int level = NPCChargeLevel::Pick(levels, Roll());
        const bool sent = actor->SetGraphVariableInt(kLevel, level);
        spdlog::debug("NPC charge: actor={:08X} levels={}{}{} chosen={} result={}.", actor->GetFormID(),
            levels & 1 ? "1" : "-", levels & 2 ? "2" : "-", levels & 4 ? "3" : "-", level, sent);
    }

    RE::BSEventNotifyControl Process(Sink* sink, const RE::BSAnimationGraphEvent* event, Source* source)
    {
        if (event) OnEvent(*event);
        return original(sink, event, source);
    }
}

void NPCCharge::Install()
{
    if (original) return;
    // Character's animation event sink; the player has its own table and is not affected.
    REL::Relocation<std::uintptr_t> table{ RE::VTABLE_Character[2] };
    original = reinterpret_cast<ProcessFn>(table.write_vfunc(1, Process));
    spdlog::info("NPC charge levels installed.");
}
