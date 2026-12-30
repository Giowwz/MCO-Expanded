#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

// An attack pressed around the end of the previous one is lost in two ways. This remembers it, to start it after the fade.
// - During the fade (0.2 s): MCO keeps bAllowRotation on, so the graph refuses the new attack, and the dying one plays its
//   start instead: it shows for a moment and is gone. The dying attack no longer gets the press.
// - Just before the end: MCO blends into the new attack for 0.2 s while the old clip still runs, and the old clip's own
//   attackStop ends both.
// One per animation graph. Engine-independent.
struct EarlyAttack
{
    static constexpr std::int64_t kLimit = 500;  // Milliseconds; an older press is not repeated.
    static constexpr std::int64_t kBlend = 250;  // MCO_BlendLength (200) and a few frames.

    std::unordered_set<const void*> attacks;  // Running 1HM_AttackBehavior copies; compared by address only.
    int root = -1;                            // State of 1HM_Behavior: 0 ready, 10 attack.
    std::string pending;
    std::int64_t since = 0;
    std::string pressed, chain;  // Pressed during an attack; then the attack that press began.
    std::int64_t chainAt = 0;

    // The attacks whose Ready transition asks for bAllowRotation == 0.
    static bool IsStart(std::string_view event)
    {
        constexpr std::array names{ "attackStart", "attackPowerStartInPlace", "attackPowerStartForward", "attackPowerStartBackward",
            "attackPowerStartLeft", "attackPowerStartRight", "AttackStartH2HRight", "attackPowerStartForwardH2HRightHand" };
        for (const std::string_view name : names) if (event == name) return true;
        return false;
    }
    // A weapon art chained in a window can be cut short the same way. From Ready it needs no bAllowRotation == 0.
    static bool IsChain(std::string_view event) { return IsStart(event) || event == "attackPowerStartDualWield"; }
    bool Fading() const { return root == 0 && !attacks.empty(); }
    // The attack's own machine, and the one inside each MCO attack file.
    static bool IsAttackMachine(std::string_view machine) { return machine == "1HM_AttackBehavior" || machine == "Main_StateMachine"; }
    bool Blocks(std::string_view machine, std::string_view event) const { return Fading() && IsStart(event) && IsAttackMachine(machine); }
    void Root(int state)
    {
        root = state;
        if (state != 0) pending.clear();  // The graph accepted it, or something else began.
        if (state != 10) { pressed.clear(); chain.clear(); }
    }
    // An attack machine has handled a press (start), or updated. blends: it began a transition meanwhile.
    void Attack(bool blends, std::string_view start, std::int64_t now)
    {
        if (root != 10) return;
        if (blends) {
            // MCO's short transition clip blends again by itself a moment later; the attack it leads to is still the pressed one.
            const bool goesOn = start.empty() && pressed.empty() && now - chainAt <= kBlend;
            if (!goesOn) chain = start.empty() ? std::exchange(pressed, {}) : std::string(start);
            chainAt = now;
            pressed.clear();
        }
        // Every machine gets the same press; the first may already have used it.
        else if (!start.empty() && (chain != start || now - chainAt > 10)) pressed = start;
    }
    // An attackStop from inside the graph is about to be recorded as state. True when it cut a chained attack short.
    bool Cut(int state, std::int64_t now)
    {
        if (root != 10 || state != 0 || chain.empty() || now - chainAt > kBlend) return false;
        auto event = std::move(chain);
        Root(state);
        pending = std::move(event);
        since = now;
        return true;
    }
    // The root machine has handled the event. True when it refused it and this is the first refusal.
    bool Refused(std::string_view event, std::int64_t now)
    {
        if (!Fading() || !IsStart(event)) return false;
        since = now;
        return std::exchange(pending, std::string(event)) != event;
    }
    // Returns the attack to start now, or nothing.
    std::string Ended(const void* attack, std::int64_t now)
    {
        attacks.erase(attack);
        if (!attacks.empty() || root != 0) return {};
        auto event = std::exchange(pending, {});
        return now - since <= kLimit ? event : std::string{};
    }
};
