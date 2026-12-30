#pragma once
#include <atomic>
#include <charconv>
#include <string_view>

// Preserve authored selections across deferred native/MCO startup resets.
class BashAnnotations
{
public:
    void Begin() { _normal.store(-1); _power.store(-1); _active.store(true); }
    void End() { _active.store(false); }
    bool Active() const { return _active.load(); }
    int Normal() const { return _normal.load(); }
    int Power() const { return _power.load(); }
    bool Capture(std::string_view payload)
    {
        if (!_active.load()) return false;
        constexpr std::string_view normal = "@SGVI|MCO_nextattack|";
        constexpr std::string_view power = "@SGVI|MCO_nextpowerattack|";
        std::atomic<int>* destination = nullptr;
        if (payload.starts_with(normal)) { destination = &_normal; payload.remove_prefix(normal.size()); }
        else if (payload.starts_with(power)) { destination = &_power; payload.remove_prefix(power.size()); }
        else return false;
        int value = -1;
        auto result = std::from_chars(payload.data(), payload.data() + payload.size(), value);
        if (result.ec != std::errc{} || result.ptr != payload.data() + payload.size() || value < 0 || value > 127) return false;
        destination->store(value);
        return true;
    }
private:
    std::atomic_bool _active{false};
    std::atomic<int> _normal{-1}, _power{-1};
};
