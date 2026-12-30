#include "PCH.h"
#include "PerklessBash.h"
#include "ConditionHookDiagnostics.h"
#include <array>
#include <cstring>
#include <Windows.h>
#include "Runtime.h"

namespace PerklessBash
{
    namespace
    {
        using Evaluate = bool (*)(const RE::TESConditionItem*, RE::ConditionCheckParams&);
        Evaluate original{};
        SKSE::Trampoline trampoline{ "MCOExpanded scoped bash condition" };

        std::string ModuleName(std::uintptr_t address)
        {
            HMODULE module{};
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(address), &module)) {
                std::array<wchar_t, 32768> path{};
                const auto length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
                if (length && length < path.size()) return std::filesystem::path(path.data()).filename().string();
                return "loaded_module_name_unavailable";
            }
            MEMORY_BASIC_INFORMATION info{};
            if (VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info))) {
                const auto protection = info.Protect & 0xFF;
                if (info.State == MEM_COMMIT && (protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ ||
                    protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY))
                    return "unknown_executable_memory";
                return "unknown_nonexecutable_or_uncommitted_memory";
            }
            return "unknown_unmapped_address";
        }

        void DiagnoseEntry(std::uintptr_t entry)
        {
            static bool reported = false;
            if (reported || !spdlog::default_logger()->should_log(spdlog::level::info)) return;
            reported = true;
            HMODULE module{};
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(entry), &module);
            const auto mainModule = GetModuleHandleW(nullptr);
            spdlog::info("Perkless power bash hook diagnostic: runtime={} relocation=29924 (SE/AE=29090/29924) expectedTarget=TESConditionItem::IsTrue resolvedAddress={:#x} module={} moduleBase={:#x} moduleOffset={:#x} expectedExecutable={}",
                REL::Module::get().version().string(), entry, ModuleName(entry), reinterpret_cast<std::uintptr_t>(module),
                module ? entry - reinterpret_cast<std::uintptr_t>(module) : 0, module && module == mainModule);
            spdlog::info("Perkless power bash hook diagnostic: expectedPrefix[0]=48 89 5C 24 08; expectedPrefix[1]=48 89 5C 24 10; expectedPrefix[2]=48 89 5C 24 18; expectedPrefix[3]=40 53 48 83 EC 20; expectedPrefix[4]=40 53 48 83 EC 30; expectedPrefix[5]=40 53 48 83 EC 40; expectedPrefix[6]=48 89 4C 24 08; inspect=6 overwrite=5 resume=entry+accepted_prefix_length; exact-prefix verification");
            auto address = entry;
            for (unsigned level = 0; level < 2; ++level) {
                std::array<std::uint8_t, 32> bytes{};
                SIZE_T count{};
                const bool read = ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), bytes.data(), bytes.size(), &count);
                std::string hex;
                for (SIZE_T i = 0; i < count; ++i) hex += fmt::format("{}{:02X}", i ? " " : "", bytes[i]);
                const auto branch = ConditionHookDiagnostics::Decode(address, { bytes.data(), count });
                auto destination = branch.destination;
                bool resolved = branch.detected && !branch.indirect;
                if (branch.indirect) {
                    SIZE_T pointerBytes{};
                    resolved = ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(branch.pointerSlot),
                        &destination, sizeof(destination), &pointerBytes) && pointerBytes == sizeof(destination);
                }
                const auto result = level == 0 && module && module != mainModule ? "unexpected_relocation_module" :
                    branch.detected ? "branch_entry_detected_owner_not_proven" :
                    !read ? "entry_read_incomplete" : "unrecognized_entry_stock_status_unverified";
                spdlog::info("Perkless power bash hook diagnostic: level={} address={:#x} module={} actualBytes={} bytesRead={} readComplete={} detourDetected={} detourType={} pointerSlot={:#x} destinationResolved={} detourDestination={:#x} destinationModule={} result={}",
                    level, address, ModuleName(address), hex.empty() ? "unreadable" : hex, count, read,
                    branch.detected, branch.type, branch.pointerSlot, resolved, resolved ? destination : 0,
                    resolved ? ModuleName(destination) : "unresolved", result);
                if (!resolved || !destination || destination == address || destination == entry) break;
                address = destination;
            }
            spdlog::info("Perkless power bash hook diagnostic: installation remains rejected; no entry or destination modified. Branch recognition alone does not prove third-party ownership or stock bytes.");
        }

        bool EvaluateCondition(const RE::TESConditionItem* item, RE::ConditionCheckParams& params)
        {
            if (Scope::Bypass(item, params.actionRef) || Request::Bypass(item, params.actionRef)) return true;
            return original(item, params);
        }
    }

    bool Available() { return original != nullptr; }

    void Install()
    {
        if (Available()) return;
        // This candidate is scoped to the runtime tested for the native M2 path.
        if (!Runtime::HooksVerified()) {
            spdlog::warn("Perkless power bash unavailable: unsupported runtime; M2 eligibility retained.");
            return;
        }
        const auto entry = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(29090, 29924) }.address();
        HMODULE module{};
        MEMORY_BASIC_INFORMATION memory{};
        std::array<std::uint8_t, 6> prefix{};
        SIZE_T bytesRead{};
        const bool inSkyrim = GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(entry), &module) &&
            module == GetModuleHandleW(L"SkyrimSE.exe") && module == GetModuleHandleW(nullptr);
        const bool queried = VirtualQuery(reinterpret_cast<const void*>(entry), &memory, sizeof(memory)) != 0;
        const auto protection = memory.Protect & 0xFF;
        const bool executable = queried && memory.State == MEM_COMMIT && !(memory.Protect & PAGE_GUARD) &&
            (protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ ||
                protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY);
        if (!inSkyrim || !executable ||
            !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(entry), prefix.data(), prefix.size(), &bytesRead) ||
            bytesRead != prefix.size()) {
            spdlog::warn("Perkless power bash unavailable: condition target module/protection/read validation failed; M2 eligibility retained.");
            DiagnoseEntry(entry);
            return;
        }
        const auto length = RelocatablePrefix(prefix);
        if (!length) {
            spdlog::warn("Perkless power bash unavailable: condition entry changed; M2 eligibility retained.");
            DiagnoseEntry(entry);
            return;
        }
        trampoline.create(128, reinterpret_cast<void*>(entry));
        auto* gateway = static_cast<std::uint8_t*>(trampoline.allocate(length + 14));
        std::memcpy(gateway, reinterpret_cast<const void*>(entry), length);
        // Absolute indirect jump preserves all registers/flags after copied prologue.
        constexpr std::uint8_t jump[]{ 0xFF, 0x25, 0, 0, 0, 0 };
        std::memcpy(gateway + length, jump, sizeof(jump));
        const auto resume = entry + length;
        std::memcpy(gateway + length + sizeof(jump), &resume, sizeof(resume));
        original = reinterpret_cast<Evaluate>(gateway);
        trampoline.write_branch<5>(entry, EvaluateCondition);
        FlushInstructionCache(GetCurrentProcess(), gateway, length + 14);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(entry), 5);
        spdlog::info("Perkless power bash: scoped native condition evaluator installed.");
    }
}
