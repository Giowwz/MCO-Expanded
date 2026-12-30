#pragma once

namespace Runtime
{
    // Games whose hooked functions, vtable slots and state machine layout were compared.
    // Jump ownership, the jump sender hook and the perkless bash hook stay off on any other version.
    inline bool HooksVerified()
    {
        const auto version = REL::Module::get().version();
        return version == REL::Version{ 1, 5, 97, 0 } || version == REL::Version{ 1, 6, 1170, 0 } ||
            version == REL::Version{ 1, 7, 104, 0 };
    }
}
