#pragma once
#include <algorithm>

// Changing race or form gives the player a new animation graph; a sink added to the old one hears nothing more.
// Caller holds the source's lock. A sink added during an event waits in pendingRegisters.
template <class Source, class Sink>
bool ListensTo(const Source& source, const Sink* sink)
{
    const auto in = [sink](const auto& list) { return std::find(list.begin(), list.end(), sink) != list.end(); };
    return !in(source.pendingUnregisters) && (in(source.sinks) || in(source.pendingRegisters));
}
