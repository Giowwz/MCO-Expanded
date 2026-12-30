#pragma once
#include <cstdint>
#include <string_view>

// MCO's loop charge for NPCs: the graph leaves the loop only at attackRelease, the event of a key that is let go.
// NPCs have no key, so the plugin lets go for them after a while. Engine-independent.
struct NPCLoop
{
    static constexpr int kMinHold = 300, kMaxHold = 1500;  // Milliseconds, from MCO_LoopEvent. MCO blends into the loop first.
    static constexpr int kStep = 50;

    enum class Action { kSend, kWait, kStop };

    int sent = 0, missed = 0;

    static constexpr int Hold(std::uint32_t roll) { return kMinHold + static_cast<int>(roll % (kMaxHold - kMinHold + 1)); }

    // The clip nodes keep MCO's names whatever animation Open Animation Replacer plays in them.
    static constexpr bool IsLoopClip(std::string_view node) { return node.starts_with("MCO_ClipGenerator_MCO_powerattackloop"); }

    // Every step. The graph ignores the event while it still blends into the loop, so repeat it until the loop is gone.
    Action Next(bool looping)
    {
        if (looping) return ++sent <= 200 ? Action::kSend : Action::kStop;
        return !sent && ++missed <= 5 ? Action::kWait : Action::kStop;  // Most power attacks have no loop.
    }
};
