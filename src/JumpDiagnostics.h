#pragma once
namespace JumpDiagnostics
{
    // Sender capture remains installed regardless of all logging flags.
    bool KnownExternal(const RE::hkbContext&, const RE::hkbEvent*);
    std::shared_ptr<spdlog::logger> ProvenanceLogger();
    template<class... Args> void Note(spdlog::format_string_t<Args...> format, Args&&... args)
    {
        const auto logger = ProvenanceLogger();
        if (!spdlog::should_log(spdlog::level::debug) && !logger) return;
        const auto message = fmt::format(format, std::forward<Args>(args)...);
        spdlog::debug("{}", message);
        if (logger) logger->info("{}", message);
    }
    template<class... Args> void Warn(spdlog::format_string_t<Args...> format, Args&&... args)
    {
        const auto logger = ProvenanceLogger();
        if (!spdlog::should_log(spdlog::level::warn) && !logger) return;
        const auto message = fmt::format(format, std::forward<Args>(args)...);
        spdlog::warn("{}", message);
        if (logger) logger->warn("{}", message);
    }
    void Install();
    void Request(std::string_view kind);
    void Activated(RE::hkbStateMachine*, const RE::hkbContext&);
    void StateEvent(RE::hkbStateMachine*, const RE::hkbContext&, const RE::hkbEvent*, bool after);
    RE::hkbNode* OriginalSender(const RE::hkbContext&, const RE::hkbEvent*);
}
