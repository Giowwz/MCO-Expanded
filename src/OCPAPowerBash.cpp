#include "PCH.h"
#include "OCPAPowerBash.h"
#include <Windows.h>
#include <array>
#include <cstring>

namespace OCPAPowerBash
{
    namespace
    {
        std::uintptr_t module{};
        Handler handler{};
        using PowerAttack = void (*)();
        PowerAttack original{};
        SKSE::Trampoline trampoline{ "MCOExpanded OCPA power bash" };

        void Dispatch()
        {
            // Verified build's globals; OCPA has already checked key-down,
            // modifiers, stamina settings, menus, and dual-key arbitration.
            const auto key = *reinterpret_cast<const std::uint32_t*>(module + 0x5C2B8);
            const auto modifier = *reinterpret_cast<const int*>(module + 0x5C2B4);
            RouteInvocation([=] { return handler(key, modifier); }, [] { original(); });
            // An adopted invocation never enters PowerAttack(), so neither its
            // preparatory task nor its detached 200 ms worker can also run.
        }

        bool SupportedFile(HMODULE loaded)
        {
            std::array<wchar_t, 32768> path{};
            const auto count = GetModuleFileNameW(loaded, path.data(), static_cast<DWORD>(path.size()));
            if (!count || count == path.size()) return false;
            std::ifstream file(std::filesystem::path(path.data()), std::ios::binary);
            std::uint64_t hash = 14695981039346656037ULL;
            std::size_t size = 0;
            char value;
            while (file.get(value)) {
                hash = (hash ^ static_cast<unsigned char>(value)) * 1099511628211ULL;
                ++size;
            }
            // Full-file identity plus the live call bytes below. Unknown builds
            // or another hook at this site fail closed to Candidate 1 behavior.
            return file.eof() && size == 407040 && hash == 0xAFCFBEA25144B536ULL;
        }
    }

    bool UsesDelayedAction() { return !original && GetModuleHandleW(L"OneClickPowerAttack.dll"); }

    void Install(Handler callback)
    {
        if (original) return;
        const auto loaded = GetModuleHandleW(L"OneClickPowerAttack.dll");
        if (!loaded) return;
        if (!SupportedFile(loaded)) {
            spdlog::info("Power bash: this One Click Power Attack version is not recognized; its own short delay applies.");
            return;
        }
        module = reinterpret_cast<std::uintptr_t>(loaded);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(module + dos->e_lfanew);
        constexpr std::array<unsigned char, 5> call{ 0xE8, 0xC5, 0xD9, 0xFF, 0xFF };
        if (nt->FileHeader.TimeDateStamp != 0x64162F04 || nt->OptionalHeader.SizeOfImage != 0x67000 ||
            std::memcmp(reinterpret_cast<void*>(module + 0x4A06), call.data(), call.size()) != 0) {
            spdlog::warn("Immediate power bash unavailable: OCPA call site changed; native preparation retained.");
            return;
        }
        handler = callback;
        original = reinterpret_cast<PowerAttack>(module + 0x23D0);
        // Separate allocation near OCPA: do not consume/recreate the jump hook's trampoline.
        trampoline.create(64, reinterpret_cast<void*>(module + 0x4A06));
        trampoline.write_call<5>(module + 0x4A06, Dispatch);
        spdlog::info("Immediate power bash: verified OCPA input call intercepted before delayed-worker creation.");
    }
}
