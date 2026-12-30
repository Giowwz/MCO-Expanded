#pragma once
#include "PCH.h"
#include "AttackKeyRules.h"

	struct Settings
	{
		static constexpr AttackKeys::Binding kDefaultPowerAttack{ 256, 42 };  // Left Shift and the left mouse button.
		static constexpr AttackKeys::Binding kDefaultWeaponArt{ 257, 42 };    // Left Shift and the right mouse button.
		std::atomic<std::uint32_t> powerAttackKey{ kDefaultPowerAttack.key };
		std::atomic<int> powerAttackModifier{ kDefaultPowerAttack.modifier };
		std::atomic<std::uint32_t> weaponArtKey{ kDefaultWeaponArt.key };
		std::atomic<int> weaponArtModifier{ kDefaultWeaponArt.modifier };
		AttackKeys::Binding PowerBinding() const { return { powerAttackKey.load(), powerAttackModifier.load() }; }
		AttackKeys::Binding WeaponArtBinding() const { return { weaponArtKey.load(), weaponArtModifier.load() }; }
		// Our INI, or what One Click Power Attack was set to when our INI says -1. While that mod is loaded, always its keys.
		void ResolveKeys(bool ocpaLoaded);
		// Key 0 clears it. The same choice for the other attack is cleared there.
		bool SetAttackKey(AttackKeys::Kind kind, AttackKeys::Binding binding);
		bool ResetAttackKey(AttackKeys::Kind kind);
		bool enableNormal{ true };
        bool enableMainLog{ true };
        bool enableDetailedLog{ false };
        bool enableJumpStartLog{ false };
        bool enableStateTrace{ false };
		std::atomic_bool holdAttackToContinueNormalAttacks{ false };
		bool SetHoldAttackToContinueNormalAttacks(bool enabled);
		static std::filesystem::path ConfigPath() { return std::filesystem::current_path() / "Data/SKSE/Plugins/MCOExpanded.ini"; }
		static std::filesystem::path LegacyConfigPath() { return ConfigPath().parent_path() / "MCOJumpAttackInput.ini"; }
		static std::filesystem::path LoadPath();
		bool enablePower{ true };
		bool enableSprintChaining{ true };
		std::atomic_bool enablePerklessSprintPower{ true };
		std::atomic_bool enablePerklessPowerBash{ true };
		std::atomic_bool useVanillaWeaponSpeed{ false };
		bool SetPerklessSprintPower(bool enabled);
		bool SetPerklessPowerBash(bool enabled);
		bool SetUseVanillaWeaponSpeed(bool enabled);

		static Settings& GetSingleton()
		{
			static Settings singleton;
			return singleton;
		}

		void Load()
		{
			const auto path = LoadPath();
			std::ifstream input(path);
			if (!input) {
				spdlog::warn("Settings file not found at '{}'; using defaults.", path.string());
				return;
			}

			auto trim = [](std::string value) {
				const auto first = value.find_first_not_of(" \t\r\n");
				if (first == std::string::npos) {
					return std::string{};
				}
				const auto last = value.find_last_not_of(" \t\r\n");
				return value.substr(first, last - first + 1);
			};

			std::string line;
			while (std::getline(input, line)) {
				const auto comment = line.find_first_of(";#");
				if (comment != std::string::npos) {
					line.erase(comment);
				}
				const auto separator = line.find('=');
				if (separator == std::string::npos) {
					continue;
				}

				auto key = trim(line.substr(0, separator));
				auto value = trim(line.substr(separator + 1));
				std::ranges::transform(key, key.begin(), [](unsigned char character) {
					return static_cast<char>(std::tolower(character));
				});

				try {
					if (key == "enablemainlog" || key == "enabledetailedlog" || key == "enablejumpstartlog" || key == "enablestatetrace") {
                        auto normalized = value;
                        std::ranges::transform(normalized, normalized.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        const bool enabled = normalized == "true" ? true : normalized == "false" ? false : std::stoi(value) != 0;
                        if (key == "enablemainlog") enableMainLog = enabled;
                        else if (key == "enabledetailedlog") enableDetailedLog = enabled;
                        else if (key == "enablejumpstartlog") enableJumpStartLog = enabled;
                        else enableStateTrace = enabled;
                    } else if (key == "powerattackkey") {
						_iniPowerKey = std::stoi(value);
					} else if (key == "powerattackmodifier") {
						_iniPowerModifier = std::stoi(value);
					} else if (key == "weaponartkey") {
						_iniArtKey = std::stoi(value);
					} else if (key == "weaponartmodifier") {
						_iniArtModifier = std::stoi(value);
					} else if (key == "enablenormal") {
						enableNormal = std::stoi(value) != 0;
					} else if (key == "holdattacktocontinuenormalattacks") {
						holdAttackToContinueNormalAttacks.store(std::stoi(value) != 0);
					} else if (key == "enablepower") {
						enablePower = std::stoi(value) != 0;
					} else if (key == "enablesprintchaining") {
						enableSprintChaining = std::stoi(value) != 0;
					} else if (key == "enableperklesssprintpower") {
						enablePerklessSprintPower.store(value == "true" ? true : value == "false" ? false : std::stoi(value) != 0);
					} else if (key == "enableperklesspowerbash") {
						enablePerklessPowerBash.store(value == "true" ? true : value == "false" ? false : std::stoi(value) != 0);
					} else if (key == "usevanillaweaponspeed") {
						useVanillaWeaponSpeed.store(value == "true" ? true : value == "false" ? false : std::stoi(value) != 0);
					}
				} catch (...) {
					spdlog::warn("Ignoring invalid setting '{}={}'.", key, value);
				}
			}

			_ocpa = ReadOCPASettings();
			ResolveKeys(false);  // Again once every plugin is loaded.

			spdlog::info(
				"Settings: EnableNormal={}, EnablePower={}, EnableSprintChaining={}, EnablePerklessSprintPower={}, EnablePerklessPowerBash={}, UseVanillaWeaponSpeed={}.",
				enableNormal,
				enablePower,
				enableSprintChaining,
				enablePerklessSprintPower.load(),
				enablePerklessPowerBash.load(),
				useVanillaWeaponSpeed.load());
		}

	private:
		// What One Click Power Attack was set to; its file lists only what the player changed.
		struct OCPASettings
		{
			bool found = false;
			AttackKeys::Binding power{ 257, -1 }, dual{ 257, 42 };  // Its defaults: right mouse, with Shift for both hands.
		};

		OCPASettings _ocpa;
		int _iniPowerKey{ -1 }, _iniPowerModifier{ -1 }, _iniArtKey{ -1 }, _iniArtModifier{ -1 };

		static OCPASettings ReadOCPASettings();
	};
