#pragma once
#include <atomic>
#include <cstdint>

// One task token per accepted OCPA invocation. No elapsed-time input filter.
class ImmediateBashRequest
{
public:
    std::uint64_t Begin()
    {
        const auto token = _epoch.fetch_add(1) + 1;
        _pending.store(token);
        return token;
    }
    bool Pending() const { return _pending.load() != 0; }
    bool Owned() const { return Pending() || _inFlight.load(); }
    void NativeStarted() { _inFlight.store(true); }
    void NativeFinished() { _inFlight.store(false); }
    bool Take(std::uint64_t token)
    {
        return token && _pending.compare_exchange_strong(token, 0);
    }
    void Cancel() { _pending.store(0); _inFlight.store(false); }
private:
    std::atomic<std::uint64_t> _epoch{0}, _pending{0};
    std::atomic_bool _inFlight{false};
};
