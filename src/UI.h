#pragma once
#include <cstdint>
#include <string>

namespace MCOUI
{
    void Register();
    std::string KeyName(std::uint32_t key);
    // A key pressed or let go in the menu. True when it answered "press a key" and is therefore not for anything else.
    bool OfferKey(std::uint32_t key, bool down);
}
