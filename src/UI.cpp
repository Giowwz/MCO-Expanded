#include "PCH.h"
#include "Settings.h"
#include "SKSEMenuFramework.h"
#include "UI.h"
#include "AttackSpeed.h"
#include "AttackKeys.h"
#include "InputKeys.h"
#include <Windows.h>
#include <chrono>
#include <mutex>
#include <utility>

namespace MCOUI
{
    namespace
    {
        using AttackKeys::Kind;
        constexpr std::uint32_t kEscape = 0x01;
        std::mutex lock;  // Input and drawing may run on different threads.
        Kind choosing = Kind::kNone;
        AttackKeys::Capture capture;
        std::int64_t pressedAt = 0;
        std::uint32_t swallow = 0;  // The mouse button just chosen: letting it go must not click what is under the pointer.
        std::int64_t swallowAt = 0;
        const char* refusal = nullptr;
        std::atomic<std::int64_t> shownAt{ 0 };
        bool canChoose = false;  // This version of the menu framework can report a key press.

        std::int64_t Now()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        bool __stdcall OnMenuInput(RE::InputEvent* event)
        {
            const auto* button = event ? event->AsButtonEvent() : nullptr;
            const auto key = button && (button->IsDown() || button->IsUp()) ? InputKeys::Unified(*button) : std::nullopt;
            return key && OfferKey(*key, button->IsDown());
        }

        void Choose(const AttackKeys::Binding& binding)  // Under the lock.
        {
            const auto kind = std::exchange(choosing, Kind::kNone);
            if (binding.key >= 256 && binding.key < 264) { swallow = binding.key; swallowAt = Now(); }
            if (binding.modifier < 0 && AttackKeys::IsAttackButton(binding.key))
                refusal = "That button is your normal attack. Hold another key or button while you press it.";
            else Settings::GetSingleton().SetAttackKey(kind, binding);
        }

        // Works also where the menu framework does not report a key being let go.
        void FinishCapture()
        {
            std::lock_guard hold(lock);
            const auto now = Now();
            if (swallow) {
                if (AttackKeys::Held(swallow)) swallowAt = now;
                else if (now - swallowAt > 200) swallow = 0;
            }
            if (choosing == Kind::kNone || !capture.first || now - pressedAt < 100 || AttackKeys::Held(capture.first)) return;
            if (const auto binding = capture.Up(capture.first)) Choose(*binding);
        }

        std::string BindingName(const AttackKeys::Binding& binding)
        {
            return (binding.key && binding.modifier > 0 ? KeyName(static_cast<std::uint32_t>(binding.modifier)) + " + " : std::string{}) + KeyName(binding.key);
        }

        void KeyRow(const char* title, const std::string& id, Kind kind, const AttackKeys::Binding& binding)
        {
            const auto clicked = [&](const char* text) {
                const bool pressed = ImGuiMCP::Button((std::string(text) + "##" + id).c_str());
                std::lock_guard hold(lock);
                if (!pressed || swallow) return false;
                choosing = Kind::kNone;
                capture = {};
                refusal = nullptr;
                return true;
            };
            std::unique_lock hold(lock);
            const bool waiting = choosing == kind;
            hold.unlock();
            const std::string text = std::string(title) + ": " + (waiting ? "press a key, or hold one and press another (Esc cancels)" : BindingName(binding));
            ImGuiMCP::TextUnformatted(text.c_str());
            ImGuiMCP::SameLine();
            if (clicked("Change")) {
                hold.lock();
                choosing = kind;
                hold.unlock();
            }
            ImGuiMCP::SameLine();
            if (clicked("Clear")) Settings::GetSingleton().SetAttackKey(kind, {});
            ImGuiMCP::SameLine();
            if (clicked("Default")) Settings::GetSingleton().ResetAttackKey(kind);
        }

        void KeyRows()
        {
            FinishCapture();
            const auto& settings = Settings::GetSingleton();
            KeyRow("Power Attack Key", "PowerAttackKey", Kind::kPower, settings.PowerBinding());
            KeyRow("Weapon Art Key", "WeaponArtKey", Kind::kWeaponArt, settings.WeaponArtBinding());
            std::unique_lock hold(lock);
            const char* text = refusal;
            hold.unlock();
            if (text) ImGuiMCP::TextUnformatted(text);
        }
    }

    std::string KeyName(std::uint32_t key)
    {
        static constexpr const char* mouse[] = { "Left Mouse", "Right Mouse", "Middle Mouse", "Mouse 4", "Mouse 5", "Mouse 6",
            "Mouse 7", "Mouse 8", "Mouse Wheel Up", "Mouse Wheel Down" };
        static constexpr const char* gamepad[] = { "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right", "Start", "Back",
            "Left Stick", "Right Stick", "LB", "RB", "A", "B", "X", "Y", "LT", "RT" };
        if (key == 0) return "not set";
        if (key >= 256 && key < 256 + std::size(mouse)) return mouse[key - 256];
        if (key >= 266 && key < 266 + std::size(gamepad)) return std::string("Gamepad ") + gamepad[key - 266];
        if (key == 0x45) return "Num Lock";  // Windows has these two the other way round.
        if (key == 0xC5) return "Pause";
        wchar_t wide[64]{};
        char name[256]{};
        // The game's numbers are scan codes; from 128 on, the ones Windows calls extended.
        const LONG code = static_cast<LONG>((key & 0x7F) << 16 | (key & 0x80 ? 1u << 24 : 0u));
        if (key < 256 && GetKeyNameTextW(code, wide, static_cast<int>(std::size(wide))) &&
            WideCharToMultiByte(CP_UTF8, 0, wide, -1, name, static_cast<int>(std::size(name)), nullptr, nullptr)) return name;
        return "key " + std::to_string(key);
    }

    bool OfferKey(std::uint32_t key, bool down)
    {
        std::lock_guard hold(lock);
        if (choosing == Kind::kNone) return false;
        if (Now() - shownAt.load() > 500) {  // The page was closed meanwhile: this press is for the game.
            choosing = Kind::kNone;
            capture = {};
            return false;
        }
        if (down && key == kEscape) {
            choosing = Kind::kNone;
            capture = {};
            return true;
        }
        if (down) pressedAt = Now();
        else if (capture.first != key) return false;  // Letting go of the click on "Change".
        if (const auto binding = down ? capture.Down(key) : capture.Up(key)) Choose(*binding);
        return true;
    }

    static void __stdcall Render()
    {
        auto& settings = Settings::GetSingleton();
        shownAt.store(Now());
        if (canChoose && AttackKeys::Active()) {
            KeyRows();
        } else if (canChoose) {
            ImGuiMCP::TextUnformatted("One Click Power Attack is installed, so its keys are used. Remove it to choose the keys here.");
        }
        bool sprint = settings.enablePerklessSprintPower.load();
        if (ImGuiMCP::Checkbox("Perkless Sprint Power Attack", &sprint)) settings.SetPerklessSprintPower(sprint);
        bool bash = settings.enablePerklessPowerBash.load();
        if (ImGuiMCP::Checkbox("Perkless Power Bash", &bash)) settings.SetPerklessPowerBash(bash);
        bool speed = settings.useVanillaWeaponSpeed.load();
        const char* speedLabel = AttackSpeed::StoodDown() ?
            "Use Vanilla Weapon Speed (inactive: Ultimate Attack Speed Fix is installed)" : "Use Vanilla Weapon Speed";
        if (ImGuiMCP::Checkbox(speedLabel, &speed)) settings.SetUseVanillaWeaponSpeed(speed);
        bool enabled = settings.holdAttackToContinueNormalAttacks.load();
        if (ImGuiMCP::Checkbox("Hold Attack to Continue Normal Attacks", &enabled)) {
            settings.SetHoldAttackToContinueNormalAttacks(enabled);
        }
    }

    void Register()
    {
        static bool registered = false;
        if (registered) return;
        if (!SKSEMenuFramework::IsInstalled() || !GetMenuFrameworkModule()) {
            spdlog::info("SKSE Menu Framework unavailable; saved/default input settings remain active.");
            return;
        }
        // The supplied Checkbox wrapper calls this export without a null check.
        if (!GetMenuFrameworkFunction<void*>("igCheckbox") ||
            !GetMenuFrameworkFunction<void*>("AddSectionItem")) {
            spdlog::warn("SKSE Menu Framework required exports unavailable; settings UI skipped.");
            return;
        }
        canChoose = GetMenuFrameworkFunction<void*>("igButton") && GetMenuFrameworkFunction<void*>("igTextUnformatted") &&
            GetMenuFrameworkFunction<void*>("igSameLine") && GetMenuFrameworkFunction<void*>("RegisterInpoutEvent");
        if (canChoose) SKSEMenuFramework::AddInputEvent(OnMenuInput);
        else spdlog::warn("This SKSE Menu Framework version cannot capture keys; set the attack keys in MCOExpanded.ini.");
        SKSEMenuFramework::SetSection("MCO Expanded");
        SKSEMenuFramework::AddSectionItem("Gameplay", Render);
        registered = true;
        spdlog::info("Registered MCO Expanded/Gameplay.");
    }
}
