#include "PCH.h"
#include "Settings.h"
#include "NormalAttackInput.h"
#include "NormalHoldState.h"
#include "JumpOwnership.h"
#include "InputKeys.h"
#include "AttackKeys.h"

namespace NormalAttackInput
{
    namespace
    {
        NormalHoldState state;
        std::atomic<std::uint64_t> generation{0};

        bool PhysicalAttackHeld()
        {
            auto* input = RE::BSInputDeviceManager::GetSingleton();
            auto* mapping = RE::ControlMap::GetSingleton();
            auto* events = RE::UserEvents::GetSingleton();
            if (!input || !mapping || !events) return false;
            if (AttackKeys::Active()) {  // Not while that button does another attack, as with Shift.
                for (const auto device : { RE::INPUT_DEVICE::kKeyboard, RE::INPUT_DEVICE::kMouse, RE::INPUT_DEVICE::kGamepad })
                    if (const auto key = InputKeys::Mapped(events->rightAttack.c_str(), device); key && AttackKeys::Claimed(key) && InputKeys::Held(key)) return false;
            }
            const auto keyboardKey = mapping->GetMappedKey(events->rightAttack.c_str(), RE::INPUT_DEVICE::kKeyboard);
            if (auto* keyboard = input->GetKeyboard(); keyboard && keyboardKey > 0 && keyboardKey < 255 &&
                (keyboard->GetRuntimeData().curState[keyboardKey] & 0x80)) return true;
            const auto mouseKey = mapping->GetMappedKey(events->rightAttack.c_str(), RE::INPUT_DEVICE::kMouse);
            if (auto* mouse = input->GetMouse(); mouse && mouseKey < 8 &&
                (mouse->GetRuntimeData().dInputNextState.rgbButtons[mouseKey] & 0x80)) return true;
            const auto padKey = mapping->GetMappedKey(events->rightAttack.c_str(), RE::INPUT_DEVICE::kGamepad);
            return input->IsGamepadEnabled() && input->GetGamepad() && padKey != 255 && padKey != 0xFFFFFFFF &&
                input->GetGamepad()->IsPressed(padKey);
        }

        bool Eligible(RE::PlayerCharacter& player, bool jumpOwned)
        {
            auto* ui = RE::UI::GetSingleton();
            auto* controls = RE::PlayerControls::GetSingleton();
            if ((ui && ui->GameIsPaused()) || !controls || controls->blockPlayerInput ||
                !player.Is3DLoaded() || player.IsBlocking() || player.IsInKillMove()) return false;
            const auto* actor = player.AsActorState();
            if (actor->IsSprinting() || actor->GetWeaponState() != RE::WEAPON_STATE::kDrawn ||
                actor->GetSitSleepState() != RE::SIT_SLEEP_STATE::kNormal ||
                actor->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal ||
                actor->GetFlyState() != RE::FLY_STATE::kNone) return false;
            for (const auto* name : {"IsFirstPerson", "bInJumpState", "MCO_InBash", "IsBashing",
                    "MCO_IsPowerAttacking", "MCO_InSprintAttack", "MCO_InSprintPowerAttack", "BFCO_IsCharging"}) {
                // The owned normal window explicitly permits both 410 -> normal
                // and 415 -> normal. All other grounded safety checks still apply.
                if (jumpOwned && (std::string_view(name) == "bInJumpState" || std::string_view(name) == "MCO_IsPowerAttacking")) continue;
                bool active = false;
                if (player.GetGraphVariableBool(name, active) && active) return false;
            }
            // MCO_AttackInitiate identifies the active normal attack. The parent's
            // MCO_currentattack can stay 0 while its child is playing a valid attack.
            int right = -1, left = -1;
            return player.GetGraphVariableInt("iRightHandType", right) &&
                player.GetGraphVariableInt("iLeftHandType", left) &&
                right >= 0 && right <= 6 && left >= 0 && left != 7 && left != 8 && left != 12;
        }

        void TryContinue(bool logWindow = false)
        {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player) return;
            const auto& settings = Settings::GetSingleton();
            const bool enabled = settings.holdAttackToContinueNormalAttacks.load() && settings.enableNormal;
            const bool held = PhysicalAttackHeld();
            const bool jumpOwned = JumpOwnership::IsActive(*player);
            const bool eligible = Eligible(*player, jumpOwned);
            if (logWindow) {
                int counter = -1;
                player->GetGraphVariableInt("MCO_currentattack", counter);
                spdlog::debug("Normal hold window: enabled={}, held={}, eligible={}, normal={}, counter={} (diagnostic only)",
                    enabled, held, eligible, state.normal, counter);
            }
            const bool take = jumpOwned ? JumpOwnership::TakeNormalHold(*player, enabled, held, eligible) :
                state.Take(enabled, held, eligible);
            if (take) {
                // Use the same event as existing normal chains. MCO selects its
                // authored next attack; no index overrides, timers, or power events.
                const bool sent = player->NotifyAnimationGraph("attackStart");
                spdlog::debug("Held normal attack continuation submitted: {} (jump ownership={})", sent, jumpOwned);
            }
        }
    }

    void Reset()
    {
        const auto epoch = ++generation;
        SKSE::GetTaskInterface()->AddTask([epoch] { if (generation.load() == epoch) state.End(); });
    }

    void OnInput(RE::InputEvent* events)
    {
        // Cancel before a separate power-key press can compete with a queued repeat.
        bool powerDown = false;
        for (auto* event = events; event; event = event->next) {
            auto* button = event->AsButtonEvent();
            if (!button || !button->IsDown()) continue;
            if (AttackKeys::IsPowerKey(*button)) powerDown = true;
        }
        const auto epoch = generation.load();
        SKSE::GetTaskInterface()->AddTask([epoch, powerDown] {
            if (generation.load() != epoch) return;
            if (powerDown) {
                state.End();
                if (auto* player = RE::PlayerCharacter::GetSingleton()) JumpOwnership::CancelNormalHold(*player);
            }
            else TryContinue();
        });
    }

    void OnAnimation(std::string_view tag)
    {
        const bool begin = NormalHoldState::IsBegin(tag);
        const bool open = tag == "MCO_WinOpen";
        const bool close = tag == "MCO_WinClose";
        const bool end = NormalHoldState::IsEnd(tag);
        if (!begin && !open && !close && !end) return;
        const auto epoch = (begin || end) ? ++generation : generation.load();
        SKSE::GetTaskInterface()->AddTask([epoch, tag = std::string(tag), open] {
            if (generation.load() != epoch) return;
            state.OnAnimation(tag);
            // Window annotations can arrive with no new input event that frame.
            TryContinue(open);
        });
    }
}
