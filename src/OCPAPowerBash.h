#pragma once
#include <cstdint>

namespace OCPAPowerBash
{
    // true transfers this exact invocation; false calls original OCPA unchanged.
    using Handler = bool (*)(std::uint32_t key, int modifier);
    void Install(Handler handler);
    // OCPA is loaded, but its input call was not intercepted: it sends its own
    // normal bash action, then its power action about 200 ms later.
    bool UsesDelayedAction();

    template <class Handle, class Original>
    void RouteInvocation(Handle handle, Original original)
    {
        if (!handle()) original();
    }
}
