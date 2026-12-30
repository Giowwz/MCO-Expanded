#pragma once
#include <array>
#include <atomic>
#include <span>
#include <cstddef>
#include <cstdint>

namespace PerklessBash
{
    // Thread-local, exact condition-node and subject identity; never changes an IDLE.
    class Scope
    {
    public:
        Scope(const void* player, std::span<const void* const> nodes) :
            _player(player), _nodes(nodes), _previous(_active) { _active = this; }
        ~Scope() { _active = _previous; }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
        static bool Bypass(const void* node, const void* subject)
        {
            if (!_active || !subject || subject != _active->_player) return false;
            for (auto expected : _active->_nodes) if (expected && node == expected) {
                ++_active->_hits;
                return true;
            }
            return false;
        }
        std::size_t Hits() const { return _hits; }
    private:
        inline static thread_local Scope* _active{};
        const void* _player;
        std::span<const void* const> _nodes;
        Scope* _previous;
        std::size_t _hits{};
    };

    // The same exact-node bypass, held until OCPA's delayed native power action
    // arrives. Used when the OCPA build is unknown and its input call is not ours.
    class Request
    {
    public:
        static bool Arm(const void* player, std::span<const void* const> nodes)
        {
            Clear();
            if (!player || nodes.empty() || nodes.size() > _nodes.size()) return false;
            for (std::size_t i = 0; i < _nodes.size(); ++i) _nodes[i].store(i < nodes.size() ? nodes[i] : nullptr);
            _hits.store(0);
            _player.store(player);
            return true;
        }
        // Number of skipped perk checks, or -1 when nothing was armed.
        static int Clear() { return _player.exchange(nullptr) ? _hits.load() : -1; }
        static bool Bypass(const void* node, const void* subject)
        {
            const auto* player = _player.load(std::memory_order_acquire);
            if (!player || subject != player || !node) return false;
            for (auto& expected : _nodes) if (node == expected.load()) {
                _hits.fetch_add(1);
                return true;
            }
            return false;
        }
    private:
        inline static std::atomic<const void*> _player{};
        inline static std::array<std::atomic<const void*>, 4> _nodes{};
        inline static std::atomic_int _hits{};
    };

    // Whole, position-independent instructions only. Unknown/already-hooked entries fail closed.
    inline std::size_t RelocatablePrefix(std::span<const std::uint8_t> b)
    {
        // Observed at Skyrim 1.6.1170 AE ID 29924, RVA 0x4A05E0.
        if (b.size() >= 5 && b[0] == 0x48 && b[1] == 0x89 && b[2] == 0x4C &&
            b[3] == 0x24 && b[4] == 0x08) return 5; // mov [rsp+8],rcx
        if (b.size() >= 5 && b[0] == 0x48 && b[1] == 0x89 && b[2] == 0x5C && b[3] == 0x24 &&
            (b[4] == 0x08 || b[4] == 0x10 || b[4] == 0x18)) return 5; // mov [rsp+disp8],rbx
        if (b.size() >= 6 && b[0] == 0x40 && b[1] == 0x53 && b[2] == 0x48 && b[3] == 0x83 &&
            b[4] == 0xEC && (b[5] == 0x20 || b[5] == 0x30 || b[5] == 0x40)) return 6; // push rbx; sub rsp,imm8
        return 0;
    }
}
