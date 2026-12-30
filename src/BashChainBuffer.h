#pragma once
#include <atomic>
#include <cstdint>

// Inputs wait here, never as delayed transitions inside the behavior graph.
class BashChainBuffer
{
public:
    void Begin()
    {
        _accepting.store(false);
        _epoch.fetch_add(1);
        _queued.store(0);
        _submitted.store(false);
        _accepting.store(true);
    }

    void End()
    {
        _accepting.store(false);
        _epoch.fetch_add(1);
        _queued.store(0);
    }

    std::uint64_t Epoch() const { return _epoch.load(); }

    bool Queue(bool power)
    {
        if (!_accepting.load() || _submitted.load()) return false;
        _queued.store(power ? 2 : 1);
        return true;
    }

    int Take(std::uint64_t epoch, bool normalWindow, bool powerWindow, bool recovery)
    {
        if (!_accepting.load() || _epoch.load() != epoch || _submitted.load()) return 0;
        int kind = _queued.load();
        if (!kind || !(recovery || (kind == 2 ? powerWindow : normalWindow))) return 0;
        if (_submitted.exchange(true)) return 0;
        _queued.store(0);
        return kind;
    }

    void Rejected() { _submitted.store(false); }

private:
    std::atomic<std::uint64_t> _epoch{0};
    std::atomic<int> _queued{0};
    std::atomic_bool _accepting{false};
    std::atomic_bool _submitted{false};
};
