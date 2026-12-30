#include "PCH.h"
#include "JumpDiagnostics.h"
#include "JumpOwnershipPolicy.h"
#include "JumpOwnership.h"
#include "Settings.h"
#include "Logging.h"
#include "OpenAnimationReplacerAPI-Animations.h"
#include <Windows.h>
#include <array>
#include <cstring>
#include <spdlog/async_logger.h>
#include <spdlog/details/thread_pool.h>
#include "Runtime.h"

namespace JumpDiagnostics
{
    namespace
    {
        using DispatchFn = void (*)(RE::hkbBehaviorGraph*, const RE::hkbContext&, const RE::hkbEvent*);
        DispatchFn original{};
        struct Origin { RE::hkbCharacter* character{}; RE::hkbNode* sender{}; };
        thread_local Origin origin;
        thread_local bool snapshotRequested{};
        std::atomic_uint64_t generation{};
        std::atomic_uint64_t consumed{};
        OAR_API::Animations::IAnimationsInterface* oar{};
        std::shared_ptr<spdlog::details::thread_pool> logPool;
        std::shared_ptr<spdlog::logger> diagnosticLog;
        std::shared_ptr<spdlog::logger> provenanceLog;
        template<class... Args> void Log(spdlog::format_string_t<Args...> format, Args&&... args)
        {
            if (diagnosticLog) diagnosticLog->info(format, std::forward<Args>(args)...);
        }
        std::string_view Name(const RE::hkbNode* node)
        {
            const char* text = node ? node->name.c_str() : nullptr;
            return text ? std::string_view(text) : std::string_view{};
        }
        const char* Text(const RE::BSString& text) { const auto* p = text.c_str(); return p ? p : ""; }
        RE::PlayerCharacter* Player(const RE::hkbContext& c)
        {
            if (!c.character) return nullptr;
            auto* graph = reinterpret_cast<RE::BShkbAnimationGraph*>(reinterpret_cast<std::byte*>(c.character) - 0xC0);
            auto* p = RE::PlayerCharacter::GetSingleton();
            return p && graph->holder == p ? p : nullptr;
        }
        std::string_view LocalName(const RE::hkbContext& c, const RE::hkbEvent* e)
        {
            if (!e || !c.behavior || !c.behavior->data || !c.behavior->data->stringData) return {};
            const auto& names = c.behavior->data->stringData->eventNames;
            const int id = static_cast<int>(e->id);
            if (id < 0 || id >= names.size()) return {};
            const auto* name = names[id].c_str();
            return name ? std::string_view(name) : std::string_view{};
        }
        template<class T> T At(const void* p, std::size_t off)
        {
            T value{};
            if (p) std::memcpy(&value, static_cast<const std::byte*>(p) + off, sizeof(T));
            return value;
        }
        int Variable(RE::hkbBehaviorGraph* graph, std::string_view name)
        {
            // Read existing words only. GetGraphVariable can initialize an inactive graph.
            if (!graph || !graph->data || !graph->data->stringData) return -1;
            const auto& names = graph->data->stringData->variableNames;
            const auto* values = graph->variableValueSet.get();
            if (!values) return -1;
            const auto* words = At<const int*>(values, 0x10);
            const int count = At<int>(values, 0x18);
            for (int i = 0; i < names.size(); ++i) {
                const char* n = names[i].c_str();
                if (!n || name != n) continue;
                int index = i;
                const auto* map = graph->variableIDMap.get();
                if (map) {
                    const auto* indices = At<const int*>(map, 0x10);
                    const int n = At<int>(map, 0x18);
                    if (!indices || i >= n) return -1;
                    index = indices[i];
                }
                return words && index >= 0 && index < count ? words[index] : -1;
            }
            return -1;
        }
        void Snapshot(RE::hkbBehaviorGraph* graph, const RE::hkbContext& c)
        {
            if (!graph || !graph->activeNodes) return;
            static REL::Relocation<std::uintptr_t> clips{ RE::VTABLE_hkbClipGenerator[0] };
            static REL::Relocation<std::uintptr_t> machines{ RE::VTABLE_hkbStateMachine[0] };
            for (const auto& entry : *graph->activeNodes) {
                auto* node = entry.nodeClone;
                if (!node) continue;
                const auto table = *reinterpret_cast<std::uintptr_t*>(node);
                if (table == machines.address()) {
                    auto* m = static_cast<RE::hkbStateMachine*>(node);
                    const auto name = Name(m);
                    if (name == "1HM_Behavior" || name == "1HM_AttackBehavior" || name == "RootBehaviorGraph")
                        Log("JumpDiag gen={} MACHINE name={} ptr={:X} active={} state={} previous={} transitions={} pending={} graph={:X} character={:X}",
                            generation.load(), name, reinterpret_cast<uintptr_t>(m), m->isActive, m->currentStateID,
                            m->previousStateID, m->activeTransitions.size(), m->delayedTransitions.size(),
                            reinterpret_cast<uintptr_t>(entry.behavior), reinterpret_cast<uintptr_t>(c.character));
                } else if (table == clips.address()) {
                    auto* clip = static_cast<RE::hkbClipGenerator*>(node);
                    const auto* path = clip->animationName.c_str();
                    const auto* binding = clip->binding;
                    const float duration = binding && binding->animation ? binding->animation->duration : -1.0f;
                    Log("JumpDiag gen={} CLIP participant={:X} generator={} authoredPath={} bindingIndex={} binding={:X} animation={:X} duration={} localTime={} atEnd={} speed={} controlWeight={} character={:X}",
                        generation.load(), reinterpret_cast<uintptr_t>(clip), Name(clip), path ? path : "<unknown>",
                        clip->animationBindingIndex, reinterpret_cast<uintptr_t>(binding),
                        binding ? reinterpret_cast<uintptr_t>(binding->animation.get()) : 0, duration,
                        clip->localTime, clip->atEnd, clip->playbackSpeed,
                        clip->animationControl ? clip->animationControl->weight : -1.0f, reinterpret_cast<uintptr_t>(c.character));
                    if (oar) {
                        const auto replacement = oar->GetCurrentReplacementAnimationInfo(clip);
                        Log("JumpDiag gen={} OAR clip={:X} replacement={} variant={} submod={}", generation.load(),
                            reinterpret_cast<uintptr_t>(clip), Text(replacement.animationPath), Text(replacement.variantFilename), Text(replacement.subModName));
                    }
                }
            }
            Log("JumpDiag gen={} VAR bInJumpState={} IsAttacking={} IsNPC={} MCO_currentattack={} MCO_nextattack={} MCO_nextpowerattack={} IsAttackReady={} iWantBlock={}",
                generation.load(), Variable(graph, "bInJumpState"), Variable(graph, "IsAttacking"), Variable(graph, "IsNPC"),
                Variable(graph, "MCO_currentattack"), Variable(graph, "MCO_nextattack"), Variable(graph, "MCO_nextpowerattack"),
                Variable(graph, "IsAttackReady"), Variable(graph, "iWantBlock"));
            if (auto* player = Player(c)) Log("JumpDiag gen={} NATIVE IsInMidair={} ActorIsAttacking={} AttackState={}",
                generation.load(), player->IsInMidair(), player->IsAttacking(), static_cast<int>(player->AsActorState()->GetAttackState()));
        }
        void Dispatch(RE::hkbBehaviorGraph* graph, const RE::hkbContext& c, const RE::hkbEvent* e)
        {
            // Carry provenance across Havok's external->local event conversion.
            const auto saved = origin;
            const bool savedSnapshot = snapshotRequested;
            snapshotRequested = false;
            origin = { c.character, e ? e->sender : nullptr };
            original(graph, c, e); // Same arguments; never discard or duplicate an event here.
            if (Settings::GetSingleton().enableStateTrace && snapshotRequested && Player(c)) {
                Snapshot(graph, c);
                if (diagnosticLog) { Log("JumpDiag logOverruns={}", logPool->overrun_counter()); diagnosticLog->flush(); }
            }
            origin = saved;
            snapshotRequested = savedSnapshot;
        }
    }
    std::shared_ptr<spdlog::logger> ProvenanceLogger() { return provenanceLog; }
    bool KnownExternal(const RE::hkbContext& c, const RE::hkbEvent* e)
    {
        // Unknown provenance is not proof of input: never discard it speculatively.
        return e && c.character && origin.character == c.character && !origin.sender && !e->sender;
    }
    RE::hkbNode* OriginalSender(const RE::hkbContext& c, const RE::hkbEvent* e)
    {
        return reinterpret_cast<RE::hkbNode*>(JumpOwnership::ResolveSender(
            e ? reinterpret_cast<std::uintptr_t>(e->sender) : 0,
            reinterpret_cast<std::uintptr_t>(origin.sender), origin.character == c.character));
    }
    void Request(std::string_view kind)
    {
        const auto id = ++generation;
        Note("Jump gen={} REQUEST kind={} (diagnostic correlation, not a queued gameplay request)", id, kind);
    }
    void Activated(RE::hkbStateMachine* m, const RE::hkbContext& c)
    {
        if (!Settings::GetSingleton().enableStateTrace || !Player(c) || Name(m) != "1HM_AttackBehavior") return;
        const auto id = generation.load();
        const bool first = m->isActive && (m->currentStateID == 410 || m->currentStateID == 415) && consumed.exchange(id) != id;
        if (Settings::GetSingleton().enableStateTrace) Log("JumpDiag gen={} ACTIVATE AttackBehavior={:X} state={} active={} observedRequestConsumption={} character={:X}",
            id, reinterpret_cast<uintptr_t>(m), m->currentStateID, m->isActive, first, reinterpret_cast<uintptr_t>(c.character));
        snapshotRequested = Settings::GetSingleton().enableStateTrace; // Wait for the enclosing dispatch to finish rebuilding its active list.
    }
    void StateEvent(RE::hkbStateMachine* m, const RE::hkbContext& c, const RE::hkbEvent* e, bool after)
    {
        if (!provenanceLog && !Settings::GetSingleton().enableStateTrace) return;
        auto* player = Player(c);
        if (!player) return;
        const auto name = LocalName(c, e);
        // Names here are LOCAL IDs after Havok conversion. Log once at 1HM,
        // not at every recipient or from an unconverted external event ID.
        if (!after && provenanceLog && (Name(m) == "1HM_Behavior" ||
            (Name(m) == "RootBehaviorGraph" && name == "MCO_JumpStop"))) {
            const bool custom = name == "MCO_JumpStop" || name == "MCO_JumpAttackStart" || name == "MCO_JumpPowerAttackStart";
            const bool attack = name == "attackStart" || name == "attackPowerStartInPlace" || JumpOwnership::ReleaseEvent(name);
            if (custom || (attack && JumpOwnership::IsActive(*player))) {
                const auto* sender = OriginalSender(c, e);
                provenanceLog->info("Jump sender gen={} event={} machine={} state={} localSender={:X} originalSender={:X} senderName={} origin={}",
                    generation.load(), name, Name(m), m->currentStateID, e ? reinterpret_cast<uintptr_t>(e->sender) : 0,
                    reinterpret_cast<uintptr_t>(sender), Name(sender), sender ? "behavior" : KnownExternal(c, e) ? "external" : "unknown");
            }
        }
        if (!Settings::GetSingleton().enableStateTrace) return;
        if (name != "MCO_JumpAttackStart" && name != "MCO_JumpPowerAttackStart" &&
            name != "attackStop" && name != "attackStart" && name != "attackPowerStartInPlace") return;
        const auto machine = Name(m);
        if (machine != "1HM_AttackBehavior" && machine != "1HM_Behavior") return;
        Log("JumpDiag gen={} HANDLE_{} machine={} state={} event={} localSender={:X} originalSender={:X} character={:X}",
            generation.load(), after ? "AFTER" : "BEFORE", machine, m->currentStateID, name,
            e ? reinterpret_cast<uintptr_t>(e->sender) : 0, reinterpret_cast<uintptr_t>(OriginalSender(c, e)), reinterpret_cast<uintptr_t>(c.character));
        if (after) snapshotRequested = true;
    }
    void Install()
    {
        if (!Runtime::HooksVerified() || original) return;
        const auto& settings = Settings::GetSingleton();
        const auto directory = SKSE::log::log_directory().value_or(std::filesystem::current_path() / "Data/SKSE/Plugins");
        try {
            if (settings.enableJumpStartLog) provenanceLog = Logging::FileLogger(true, directory / "MCOExpanded-JumpStart.log", "JumpStart");
        } catch (const std::exception& error) { spdlog::error("Cannot open JumpStart log: {}", error.what()); }
        try {
          if (settings.enableStateTrace) {
            logPool = std::make_shared<spdlog::details::thread_pool>(16384, 1);
            auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((directory / "MCOExpanded-StateTrace.log").string(), true);
            diagnosticLog = std::make_shared<spdlog::async_logger>("StateTrace", sink, logPool,
                spdlog::async_overflow_policy::overrun_oldest);
            diagnosticLog->set_pattern("[%Y-%m-%d %H:%M:%S.%e] %v");
          }
        } catch (const std::exception& error) { spdlog::error("Cannot open StateTrace log: {}", error.what()); }
        // Installed at DataLoaded, after the existing diagnostic probe's PostPostLoad.
        const auto address = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(57804, 58377) }.address();
        const std::array<std::uint8_t, 7> expected{ 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x48, 0x08 };
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(address);
        const bool native = std::memcmp(bytes, expected.data(), expected.size()) == 0;
        if (!native && bytes[0] != 0xE9) {
            spdlog::critical("JumpDiag sender capture NOT installed: unexpected dispatcher entry; no speculative patch applied.");
            return;
        }
        SKSE::AllocTrampoline(128);
        auto& trampoline = SKSE::GetTrampoline();
        if (native) {
            auto* stub = static_cast<std::uint8_t*>(trampoline.allocate(21));
            std::memcpy(stub, expected.data(), 7);
            const std::array<std::uint8_t, 6> jump{ 0xFF, 0x25, 0, 0, 0, 0 };
            std::memcpy(stub + 7, jump.data(), 6);
            const auto continuation = address + 7;
            std::memcpy(stub + 13, &continuation, 8);
            original = reinterpret_cast<DispatchFn>(stub);
            FlushInstructionCache(GetCurrentProcess(), stub, 21);
        } else {
            std::int32_t displacement{};
            std::memcpy(&displacement, bytes + 1, 4);
            original = reinterpret_cast<DispatchFn>(address + 5 + displacement);
        }
        trampoline.write_branch<5>(address, Dispatch);
        if (native) REL::safe_fill(address + 5, 0x90, 2);
        if (auto module = settings.enableStateTrace ? GetModuleHandleA("OpenAnimationReplacer.dll") : nullptr) {
            const auto request = reinterpret_cast<OAR_API::Animations::_RequestPluginAPI_Animations>(GetProcAddress(module, "RequestPluginAPI_Animations"));
            if (request) oar = request(OAR_API::Animations::InterfaceVersion::V1, "MCOExpanded", REL::Version{1,0,0,0});
        }
        spdlog::info("Jump sender capture installed; chainedExistingDetour={} OAR_readOnly_API={}.", !native, oar != nullptr);
    }
}
