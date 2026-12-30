#pragma once
#include "BlockRecovery.h"
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

// Rules for the power attack and weapon art keys. Engine-independent.
// Key numbers are SKSE's: keyboard 0-255, mouse 256+, gamepad 266-281. 0 = no key.
namespace AttackKeys
{
    enum class Kind { kNone, kPower, kWeaponArt };

    struct Binding
    {
        std::uint32_t key = 0;
        int modifier = -1;  // Another key that must be held, or -1.
        bool operator==(const Binding&) const = default;
    };

    constexpr bool IsController(std::uint32_t key) { return key >= 266 && key <= 281; }

    constexpr bool Usable(const Binding& binding, std::uint32_t pressed, bool modifierHeld)
    {
        return binding.key != 0 && binding.key == pressed && (binding.modifier < 0 || modifierHeld);
    }

    // An attack that needs a second key, while that key is held. Its button may be the normal attack or block button.
    constexpr Kind Combo(std::uint32_t pressed, const Binding& power, const Binding& art, bool powerModifierHeld, bool artModifierHeld)
    {
        if (power.modifier >= 0 && Usable(power, pressed, powerModifierHeld)) return Kind::kPower;
        if (art.modifier >= 0 && Usable(art, pressed, artModifierHeld)) return Kind::kWeaponArt;
        return Kind::kNone;
    }

    // Choosing keys in the menu: one key pressed and let go, or one held while another is pressed.
    struct Capture
    {
        std::uint32_t first = 0;
        std::optional<Binding> Down(std::uint32_t key)
        {
            const bool wheel = key == 264 || key == 265;  // Never held, so never let go.
            if (first && first != key && IsController(first) == IsController(key))
                return Binding{ key, static_cast<int>(std::exchange(first, 0)) };
            first = wheel ? 0 : key;
            return wheel ? std::optional<Binding>{ Binding{ key, -1 } } : std::nullopt;
        }
        std::optional<Binding> Up(std::uint32_t key)
        {
            if (!first || first != key) return std::nullopt;
            return Binding{ std::exchange(first, 0), -1 };
        }
    };

    // isBlockKey: the player also blocks with this key. It then attacks only during an attack, so blocking keeps working.
    // blocking: that press has just raised the block at the attack's recovery; it must not start a bash as well.
    constexpr Kind Wanted(std::uint32_t pressed, const Binding& power, const Binding& art,
        bool powerModifierHeld, bool artModifierHeld, bool isBlockKey, bool attacking, bool blocking = false)
    {
        if (isBlockKey && (!attacking || blocking)) return Kind::kNone;
        const bool wantsPower = Usable(power, pressed, powerModifierHeld);
        const bool wantsArt = Usable(art, pressed, artModifierHeld);
        // One key for both: the one that needs a modifier wins while that modifier is held.
        if (wantsArt && (!wantsPower || (art.modifier >= 0 && power.modifier < 0))) return Kind::kWeaponArt;
        return wantsPower ? Kind::kPower : Kind::kNone;
    }

    // Input the game's own attack and block handler must not see.
    constexpr bool Withheld(bool attackKey, bool blockKey, bool held, float seconds, float powerDelay, bool attacking, bool hasPowerKey)
    {
        // Holding the normal attack key would become a power attack; there is a key for that now.
        if (attackKey && held && hasPowerKey && seconds >= powerDelay) return true;
        // Blocking during an attack is handled at the attack's recovery (BlockRecovery.h).
        return blockKey && attacking;
    }

    // A release the game must see: without it the game thinks block is still held. With two weapons it then turns every
    // normal attack into its dual attack, which MCO disables, and the player cannot attack.
    struct BlockRelease
    {
        bool seen = false;  // The game got the press.
        bool Withhold(bool withheld, bool up)
        {
            if (up) return !std::exchange(seen, false) && withheld;
            seen |= !withheld;
            return withheld;
        }
    };

    // The game's record above the dual wield power attack (DualPowerAttackRoot) turns down a shield or a torch in the left
    // hand. MCO only freed the record below it. True for exactly those two checks: GetEquippedItemType(left) != 10 or 11.
    constexpr bool TurnsDownShieldOrTorch(bool itemType, std::uint32_t hand, bool notEqual, float value)
    {
        return itemType && hand == 0 && notEqual && (value == 10.0f || value == 11.0f);
    }

    // A press the game refused because it came just before MCO's power window opened.
    struct Queue
    {
        static constexpr std::int64_t kLimit = 200;  // Milliseconds.
        Kind kind = Kind::kNone;
        std::int64_t since = 0;

        void Result(Kind done, bool accepted, std::int64_t now)
        {
            if (!accepted) { kind = done; since = now; }
            else if (kind == done) kind = Kind::kNone;
        }
        Kind OnAnimation(std::string_view tag, std::int64_t now) const
        {
            const bool window = tag == "MCO_PowerWinOpen" || tag == "MCO_PowerWinClose";
            return window && now - since <= kLimit ? kind : Kind::kNone;
        }
    };

    // A weapon art pressed while an attack is ending: the graph drops it until the old attack has faded out, about
    // 0.2 s after its attackStop. This asks once more when the fade is over. Normal and power attacks: EarlyAttack.h.
    struct EarlyWeaponArt
    {
        static constexpr std::int64_t kLimit = 500;  // Milliseconds; an older press is not repeated.
        static constexpr int kStep = 15;             // Between two looks at the player.
        enum class Next { kLookAgain, kAsk, kForget };

        bool waiting = false, watched = false;
        std::int64_t since = 0;
        int free = 0;

        // True when nobody is looking yet, so the caller starts to.
        bool Press(std::int64_t now)
        {
            waiting = true;
            since = now;
            free = 0;
            return !std::exchange(watched, true);
        }
        void Cancel() { waiting = false; }
        // It started after all, or something else did.
        void OnAnimation(std::string_view tag)
        {
            if (BlockRecovery::IsBegin(tag) || tag == "blockStart" || (BlockRecovery::IsInterruption(tag) && tag != "blockStop")) Cancel();
        }
        Next Look(bool ready, bool lost, std::int64_t now)
        {
            if (lost || now - since > kLimit) Cancel();
            free = ready ? free + 1 : 0;
            // Twice in a row: an attack that starts in the same moment shows itself first.
            const auto next = !waiting ? Next::kForget : free >= 2 ? Next::kAsk : Next::kLookAgain;
            if (next != Next::kLookAgain) waiting = watched = false;
            return next;
        }
    };
}
