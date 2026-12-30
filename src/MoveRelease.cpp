#include "PCH.h"
#include "MoveRelease.h"
#include "Runtime.h"
#include <chrono>
#include <mutex>

namespace
{
    std::mutex lock;
    MoveRelease release;

    std::int64_t Now()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // For the log: how far the player travels after the recovery was ended by moving. Main thread only.
    struct Travel
    {
        static constexpr std::int64_t kStep = 50, kEnd = 600;  // Milliseconds.
        bool active = false;
        std::int64_t since = 0, next = 0, held = 0;
        RE::NiPoint3 from;
        float heading = 0;
        std::string line;

        void Begin(const RE::PlayerCharacter& player)
        {
            *this = {};
            active = spdlog::should_log(spdlog::level::debug);
            since = Now();
            next = kStep;
            from = player.GetPosition();
            heading = player.GetAngleZ();
        }
        void Sample(const RE::PlayerCharacter& player, bool allowRotation, bool overridden)
        {
            if (!active) return;
            const auto age = Now() - since;
            if (allowRotation) held = age;
            if (age < next) return;
            next = age / kStep * kStep + kStep;
            const auto moved = player.GetPosition() - from;
            const float sine = std::sin(heading), cosine = std::cos(heading);
            line += std::format(" {}ms({:.1f},{:.1f}){}", age, moved.x * sine + moved.y * cosine, moved.x * cosine - moved.y * sine,
                overridden ? "*" : "");
            if (age < kEnd) return;
            active = false;
            spdlog::debug("Move recovery travel (forward,right; * = control given back early):{}; fade lasted {} ms.", line, held);
        }
    } travel;

    // The player has a graph for each camera. The game reads the visible one, but SetGraphVariableBool on the player writes to both:
    // the hidden first-person graph then kept bAllowRotation on, and the player could neither start nor stop walking there.
    struct Graph
    {
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        RE::BSTSmartPointer<RE::BShkbAnimationGraph> graph;
        explicit operator bool() const { return static_cast<bool>(graph); }
    };
    Graph VisibleGraph(const RE::PlayerCharacter& player)
    {
        Graph result;
        if (!player.GetAnimationGraphManager(result.manager) || !result.manager) return {};
        RE::BSSpinLockGuard hold(result.manager->GetRuntimeData().updateLock);
        const auto index = result.manager->GetRuntimeData().activeGraph;
        if (index < result.manager->graphs.size()) result.graph = result.manager->graphs[index];
        return result;
    }
    void SetRotation(const Graph& target, bool value)
    {
        RE::BSSpinLockGuard hold(target.manager->GetRuntimeData().updateLock);
        target.graph->SetGraphVariableBool("bAllowRotation", value);
    }

    // Each frame the game reads bAnimationDriven and bAllowRotation here, and hands the actor to its animation or to its own movement.
    struct DriveHook
    {
        static void thunk(RE::Actor* actor)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            bool rotation = false;
            if (!actor || actor != player || !player->GetGraphVariableBool("bAllowRotation", rotation)) return original(actor);
            bool overrides = false;
            {
                std::lock_guard hold(lock);
                overrides = release.Overrides(rotation, Now());
            }
            travel.Sample(*player, rotation, overrides);
            if (!overrides) return original(actor);
            const auto graph = VisibleGraph(*player);
            if (!graph) return original(actor);
            // Only this read sees the change: MCO's own conditions keep the real value.
            SetRotation(graph, false);
            original(actor);
            SetRotation(graph, true);
        }
        static inline REL::Relocation<decltype(thunk)> original;
    };
}

void MoveReleaseHook::Install()
{
    static SKSE::Trampoline trampoline{ "MCOExpanded movement release" };
    static bool installed = false;
    if (installed) return;
    if (!Runtime::HooksVerified()) {
        spdlog::warn("Movement release unavailable: unsupported game version.");
        return;
    }
    // Actor::UpdateAnimation, and the function it calls once to choose who moves the actor.
    const auto update = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36359, 37350) }.address();
    const auto drive = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36364, 37355) }.address();
    constexpr std::size_t kSize = 0x1C0;  // The shorter of the two functions, 1.5.97's.
    std::uintptr_t site = 0;
    int found = 0;
    for (std::size_t i = 0; i + 5 <= kSize; ++i) {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(update + i);
        std::int32_t offset{};
        std::memcpy(&offset, bytes + 1, sizeof(offset));
        if (bytes[0] == 0xE8 && update + i + 5 + offset == drive) { site = update + i; ++found; }
    }
    if (found != 1) {
        spdlog::warn("Movement release unavailable: {} matching calls found; another mod may use the same place.", found);
        return;
    }
    trampoline.create(64, reinterpret_cast<void*>(site));
    DriveHook::original = trampoline.write_call<5>(site, DriveHook::thunk);
    installed = true;
    spdlog::info("Movement release installed at +{:X}.", site - update);
}

void MoveReleaseHook::Begin(const RE::PlayerCharacter& player)
{
    {
        std::lock_guard hold(lock);
        release.Begin(Now());
    }
    travel.Begin(player);
}

void MoveReleaseHook::OnAnimation(std::string_view tag)
{
    std::lock_guard hold(lock);
    release.OnAnimation(tag);
}
