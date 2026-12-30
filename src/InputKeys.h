#pragma once
#include "PCH.h"

namespace InputKeys
{
    // SKSE/MCM key numbering, as stored by OCPA: keyboard 0-255, mouse 256+, gamepad 266-281.
    inline std::optional<std::uint32_t> Unified(const RE::ButtonEvent& event)
    {
        switch (event.GetDevice()) {
        case RE::INPUT_DEVICE::kKeyboard:
            return event.GetIDCode();
        case RE::INPUT_DEVICE::kMouse:
            return event.GetIDCode() + SKSE::InputMap::kMacro_MouseButtonOffset;
        case RE::INPUT_DEVICE::kGamepad:
            if (const auto key = SKSE::InputMap::GamepadMaskToKeycode(event.GetIDCode()); key < SKSE::InputMap::kMaxMacros) return key;
            return std::nullopt;
        default:
            return std::nullopt;
        }
    }

    inline bool Held(std::uint32_t key)
    {
        auto* input = RE::BSInputDeviceManager::GetSingleton();
        if (!input || key == 0) return false;
        if (key < 256) {
            auto* keyboard = input->GetKeyboard();
            return keyboard && (keyboard->GetRuntimeData().curState[key] & 0x80);
        }
        if (key < 264) {
            auto* mouse = input->GetMouse();
            return mouse && (mouse->GetRuntimeData().dInputNextState.rgbButtons[key - 256] & 0x80);
        }
        if (key < SKSE::InputMap::kMacro_GamepadOffset || key >= SKSE::InputMap::kMaxMacros) return false;
        return input->IsGamepadEnabled() && input->GetGamepad() &&
            input->GetGamepad()->IsPressed(SKSE::InputMap::GamepadKeycodeToMask(key));
    }

    // The key the game uses for a control on this device, or 0.
    inline std::uint32_t Mapped(std::string_view control, RE::INPUT_DEVICE device)
    {
        const auto* mapping = RE::ControlMap::GetSingleton();
        const auto key = mapping ? mapping->GetMappedKey(control, device) : 0xFF;
        if (key == 0xFF || key == 0xFFFF || key == 0xFFFFFFFF) return 0;
        if (device == RE::INPUT_DEVICE::kMouse) return key + SKSE::InputMap::kMacro_MouseButtonOffset;
        if (device != RE::INPUT_DEVICE::kGamepad) return key;
        const auto unified = SKSE::InputMap::GamepadMaskToKeycode(key);
        return unified < SKSE::InputMap::kMaxMacros ? unified : 0;
    }
}
