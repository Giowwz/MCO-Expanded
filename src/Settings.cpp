#include "PCH.h"
#include "Settings.h"
#include <Windows.h>

namespace
{
    bool SaveInput(const wchar_t* key, const wchar_t* value)
    {
        const auto path = Settings::ConfigPath();
        if (Settings::LoadPath() != path) return false;
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        const bool saved = !error && WritePrivateProfileStringW(L"Input", key, value, path.c_str());
        if (!saved) spdlog::error("Could not save a setting to '{}'; it works until the game closes. Win32 error={}",
            path.string(), GetLastError());
        return saved;
    }

    bool SaveGameplayToggle(const wchar_t* key, bool enabled) { return SaveInput(key, enabled ? L"1" : L"0"); }
}

bool Settings::SetPerklessSprintPower(bool enabled)
{
    enablePerklessSprintPower.store(enabled);
    return SaveGameplayToggle(L"EnablePerklessSprintPower", enabled);
}

bool Settings::SetPerklessPowerBash(bool enabled)
{
    enablePerklessPowerBash.store(enabled);
    return SaveGameplayToggle(L"EnablePerklessPowerBash", enabled);
}

bool Settings::SetUseVanillaWeaponSpeed(bool enabled)
{
    useVanillaWeaponSpeed.store(enabled);
    return SaveGameplayToggle(L"UseVanillaWeaponSpeed", enabled);
}

std::filesystem::path Settings::LoadPath()
{
    const auto path = ConfigPath();
    const auto legacy = LegacyConfigPath();
    std::error_code error;
    if (!std::filesystem::exists(path, error) && std::filesystem::exists(legacy, error)) {
        // Copy the full legacy file once; existing canonical settings always win.
        std::filesystem::copy_file(legacy, path, std::filesystem::copy_options::none, error);
        if (error) {
            spdlog::warn("INI migration failed: {}; reading legacy settings from '{}'", error.message(), legacy.string());
            return legacy;
        }
        spdlog::info("Migrated legacy settings to '{}'", path.string());
    }
    return path;
}

bool Settings::SetHoldAttackToContinueNormalAttacks(bool enabled)
{
    // UI and game input may run on different threads. Publish immediately.
    holdAttackToContinueNormalAttacks.store(enabled);
    std::error_code error;
    const auto path = ConfigPath();
    if (LoadPath() != path) {
        spdlog::error("Cannot save canonical settings until legacy INI migration succeeds; runtime value={}", enabled);
        return false;
    }
    std::filesystem::create_directories(path.parent_path(), error);
    // Update only our key in the same INI used by Load(), retaining other settings.
    const bool saved = !error && WritePrivateProfileStringW(
        L"Input", L"HoldAttackToContinueNormalAttacks", enabled ? L"1" : L"0", path.c_str());
    if (!saved) {
        spdlog::error("Could not save HoldAttackToContinueNormalAttacks to '{}'; runtime value={}, Win32 error={}",
            path.string(), enabled, GetLastError());
    }
    return saved;
}

Settings::OCPASettings Settings::ReadOCPASettings()
{
    OCPASettings result;
    const auto path = std::filesystem::current_path() / "Data/MCM/Settings/OCPA.ini";
    std::ifstream input(path);
    if (!input) return result;
    result.found = true;
    const auto clean = [](std::string value) {
        const auto first = value.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return std::string{};
        value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
        std::ranges::transform(value, value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    };
    AttackKeys::Binding* binding = nullptr;
    std::string line;
    while (std::getline(input, line)) {
        if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        line = clean(line.substr(0, line.find_first_of(";#")));
        if (line.starts_with('[')) {
            binding = line == "[general]" ? &result.power : line == "[dualattack]" ? &result.dual : nullptr;
            continue;
        }
        const auto separator = line.find('=');
        if (!binding || separator == std::string::npos) continue;
        const auto key = clean(line.substr(0, separator));
        try {
            if (key == "ikeycode") binding->key = static_cast<std::uint32_t>(std::stoul(line.substr(separator + 1)));
            else if (key == "imodifierkey") binding->modifier = std::stoi(line.substr(separator + 1));
        } catch (...) {
            spdlog::warn("Ignoring invalid One Click Power Attack setting '{}'.", line);
        }
    }
    for (auto* each : { &result.power, &result.dual }) if (each->modifier < 2) each->modifier = -1;
    return result;
}

void Settings::ResolveKeys(bool ocpaLoaded)
{
    using AttackKeys::Binding;
    const auto own = [](int key, int modifier) { return Binding{ static_cast<std::uint32_t>(key), modifier > 0 ? modifier : -1 }; };
    Binding power = kDefaultPowerAttack, art = kDefaultWeaponArt;
    if (ocpaLoaded) {
        power = _ocpa.power;
        art = {};  // It handles the weapon art itself.
    } else {
        if (_iniPowerKey >= 0) power = own(_iniPowerKey, _iniPowerModifier);
        else if (_ocpa.found) power = _ocpa.power;
        if (_iniArtKey >= 0) art = own(_iniArtKey, _iniArtModifier);
        else if (_ocpa.found) art = _ocpa.dual;
    }
    powerAttackKey.store(power.key);
    powerAttackModifier.store(power.modifier);
    weaponArtKey.store(art.key);
    weaponArtModifier.store(art.modifier);
}

bool Settings::SetAttackKey(AttackKeys::Kind kind, AttackKeys::Binding binding)
{
    using AttackKeys::Kind;
    if (kind == Kind::kNone) return false;
    const auto store = [&](Kind which, AttackKeys::Binding value) {
        const bool art = which == Kind::kWeaponArt;
        (art ? weaponArtKey : powerAttackKey).store(value.key);
        (art ? weaponArtModifier : powerAttackModifier).store(value.modifier);
        (art ? _iniArtKey : _iniPowerKey) = static_cast<int>(value.key);
        (art ? _iniArtModifier : _iniPowerModifier) = value.modifier;
        const bool saved = SaveInput(art ? L"WeaponArtKey" : L"PowerAttackKey", std::to_wstring(value.key).c_str());
        return SaveInput(art ? L"WeaponArtModifier" : L"PowerAttackModifier", std::to_wstring(value.modifier).c_str()) && saved;
    };
    const auto other = kind == Kind::kPower ? Kind::kWeaponArt : Kind::kPower;
    const auto taken = other == Kind::kPower ? PowerBinding() : WeaponArtBinding();
    bool saved = store(kind, binding);
    if (binding.key && taken == binding) saved = store(other, {}) && saved;
    return saved;
}

bool Settings::ResetAttackKey(AttackKeys::Kind kind)
{
    return SetAttackKey(kind, kind == AttackKeys::Kind::kPower ? kDefaultPowerAttack : kDefaultWeaponArt);
}
